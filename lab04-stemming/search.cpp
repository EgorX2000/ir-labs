#include "search.h"
#include "json_output.h"
#include <math.h>
#include <windows.h>

#ifndef MAI_BUILD_FLAGS
#define MAI_BUILD_FLAGS ""
#endif

namespace lab {
double seconds() {
    static const double frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER ticks;
    QueryPerformanceCounter(&ticks);
    return static_cast<double>(ticks.QuadPart) / frequency;
}

namespace {

bool append_u64(bson_t* object, const char* key, uint64_t value) {
    return value <= INT64_MAX && BSON_APPEND_INT64(object, key, static_cast<int64_t>(value));
}

bool append_seconds(bson_t* object, const char* key, double value) {
    // Keep the previous output precision of six decimal places.
    return BSON_APPEND_DOUBLE(object, key, round(value * 1000000.0) / 1000000.0);
}

}

void Hit::capture(const Document& doc) {
    id = copy_text(doc.id);
    title = copy_text(doc.title ? doc.title : "");
    url = copy_text(doc.url ? doc.url : "");
    source = copy_text(doc.source ? doc.source : "");
}
Hit::~Hit() { free(id); free(title); free(url); free(source); }

void Matches::append(const Document& doc, size_t top, size_t offset) {
    const size_t index = count++;
    if (index < offset || stored == top) return;
    if (!hits) hits = new Hit[top];
    hits[stored].capture(doc);
    ++stored;
}

Search::Search(size_t top, size_t offset, size_t cache_size)
    : top_(top), offset_(offset), cache_size_(cache_size) {
    if (!top_ || top_ > 50 || cache_size_ > 1000000) throw "invalid search bounds";
    if (!digest_.start()) throw "cannot start corpus SHA-256";
    if (cache_size_) {
        cache_ = static_cast<Cache*>(calloc(cache_size_, sizeof(Cache)));
        if (!cache_) throw "not enough memory";
    }
}

void Search::prepare_query(const char* id, const char* text) {
    if (queries == max_queries) throw "at most 100 queries";
    for (size_t j = 0; j < queries; ++j)
        if (!strcmp(id, prepared[j].id)) throw "duplicate query ID";
    if (!buffer_.tokenize(text, strlen(text))) throw "invalid UTF-8 query";
    if (!buffer_.size()) throw "query contains no tokens";
    auto& query = prepared[queries];
    query.id = copy_text(id);
    query.text = copy_text(text);
    for (size_t i = 0; i < buffer_.size(); ++i) {
        const auto token = buffer_.at(i);
        const uint32_t surface = terms_.intern(token.data, token.bytes);
        const uint32_t stem = normalized(surface, token);
        const uint32_t ids[] = {surface, stem};
        for (size_t mode = 0; mode < 2; ++mode) {
            size_t j = 0;
            while (j < query.count[mode] && query.terms[mode][j] != ids[mode]) ++j;
            if (j < query.count[mode]) continue;
            if (j == max_terms) throw "at most 24 distinct terms per query";
            query.terms[mode][query.count[mode]++] = ids[mode];
        }
    }
    ++queries;
}

uint32_t Search::normalized(uint32_t surface, const Token& token) {
    Cache* line = cache_ ? &cache_[surface % cache_size_] : nullptr;
    if (line && line->key == surface) { ++cache_hits_; return line->value; }
    ++cache_misses_;
    const size_t bytes = stem_token(token.data, token.bytes);
    const uint32_t result = bytes == token.bytes ? surface : terms_.intern(token.data, bytes);
    if (line) *line = {surface, result};
    return result;
}

void Search::add_example(uint32_t surface, uint32_t stem) {
    if (example_count_ == sizeof(examples_) / sizeof(examples_[0])) return;
    for (size_t i = 0; i < example_count_; ++i)
        if (examples_[i].surface == surface) return;
    examples_[example_count_++] = {surface, stem};
}

void Search::scan_document(const Document& doc) {
    if (!doc.id || !doc.text) throw "bad corpus row";
    if (generation_ == UINT32_MAX) throw "too many documents";
    ++generation_;
    if (!digest_.update(doc.id, doc.text, doc.text_bytes)) throw "cannot update corpus SHA-256";

    const double start = seconds();
    if (!buffer_.tokenize(doc.text, doc.text_bytes)) throw "invalid UTF-8 document";
    const double parsed = seconds();
    tokenization_seconds += parsed - start;
    const size_t count = buffer_.size();
    for (size_t j = 0; j < count; ++j) {
        const auto token = buffer_.at(j);
        const uint32_t surface = terms_.intern(token.data, token.bytes);
        const uint32_t stem = normalized(surface, token);
        const uint32_t ids[] = {surface, stem};
        for (size_t mode = 0; mode < 2; ++mode) {
            auto& entry = terms_.entry(ids[mode]);
            if (!entry.seen[mode]) ++vocabulary[mode];
            entry.seen[mode] = generation_;
        }
        if (surface != stem) { ++changed; add_example(surface, stem); }
    }
    const double matched = seconds();
    stemming_seconds += matched - parsed;

    for (size_t i = 0; i < queries; ++i) {
        auto& query = prepared[i];
        for (size_t mode = 0; mode < 2; ++mode) {
            size_t j = 0;
            while (j < query.count[mode] &&
                   terms_.entry(query.terms[mode][j]).seen[mode] == generation_) ++j;
            if (j == query.count[mode]) query.modes[mode].append(doc, top_, offset_);
        }
    }
    matching_seconds += seconds() - matched;

    ++documents;
    input_bytes += doc.text_bytes;
    tokens += count;
    const char* source = doc.source ? doc.source : "";
    const uint32_t source_id = sources_.intern(source, strlen(source));
    auto& source_entry = sources_.entry(source_id);
    if (!source_entry.value) {
        if (source_count_ == sizeof(source_ids_) / sizeof(source_ids_[0])) throw "too many sources";
        source_ids_[source_count_++] = source_id;
    }
    ++source_entry.value;
}

void Search::finish() {
    if (!digest_.hexdigest(hash)) throw "cannot finalize corpus SHA-256";
}

void Search::write_result(FILE* out, const char* database, int64_t limit, double wall, bool pretty) const {
    char unicode[16];
    unicode_version(unicode);

    JsonDocument result, read, filter, projection, sort;
    const char* fields[] = {"_id", "url", "source", "title", "text"};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        char key[24];
        snprintf(key, sizeof key, "%zu", i);
        require_json(BSON_APPEND_UTF8(&projection.value, key, fields[i]));
    }
    require_json(
        BSON_APPEND_UTF8(&read.value, "database", database) &&
        BSON_APPEND_UTF8(&read.value, "collection", collection_name) &&
        BSON_APPEND_UTF8(&filter.value, "status", accepted_status) &&
        BSON_APPEND_DOCUMENT(&read.value, "filter", &filter.value) &&
        BSON_APPEND_ARRAY(&read.value, "projection", &projection.value) &&
        BSON_APPEND_INT32(&sort.value, "_id", 1) &&
        BSON_APPEND_DOCUMENT(&read.value, "sort", &sort.value) &&
        BSON_APPEND_INT64(&read.value, "limit", limit) &&
        BSON_APPEND_INT32(&read.value, "batch_size", 32) &&
        BSON_APPEND_BOOL(&read.value, "snapshot", false) &&
        BSON_APPEND_DOCUMENT(&result.value, "read", &read.value) &&
        append_u64(&result.value, "top", top_) &&
        append_u64(&result.value, "offset", offset_) &&
        append_seconds(&result.value, "wall_seconds", wall) &&
        BSON_APPEND_UTF8(&result.value, "compiler", __VERSION__) &&
        BSON_APPEND_UTF8(&result.value, "flags", MAI_BUILD_FLAGS) &&
        BSON_APPEND_UTF8(&result.value, "unicode", unicode) &&
        BSON_APPEND_UTF8(&result.value, "rules_version", token_rules) &&
        BSON_APPEND_UTF8(&result.value, "stem_policy", "snowball-ru/1.0") &&
        BSON_APPEND_UTF8(&result.value, "order", "MongoDB _id ascending; no relevance ranking"));

    JsonDocument statistics, cache, sources, examples;
    for (size_t i = 0; i < source_count_; ++i) {
        const uint32_t id = source_ids_[i];
        require_json(append_u64(&sources.value, sources_.text(id), sources_.entry(id).value));
    }
    for (size_t i = 0; i < example_count_; ++i) {
        const auto& example = examples_[i];
        require_json(BSON_APPEND_UTF8(&examples.value, terms_.text(example.surface),
                                      terms_.text(example.stem)));
    }
    require_json(
        append_u64(&statistics.value, "documents", documents) &&
        append_u64(&statistics.value, "input_bytes", input_bytes) &&
        append_u64(&statistics.value, "tokens", tokens) &&
        append_u64(&statistics.value, "changed_tokens", changed) &&
        append_u64(&statistics.value, "vocabulary", vocabulary[0]) &&
        append_u64(&statistics.value, "stem_vocabulary", vocabulary[1]) &&
        BSON_APPEND_UTF8(&statistics.value, "corpus_sha256", hash) &&
        append_seconds(&statistics.value, "tokenization_seconds", tokenization_seconds) &&
        append_seconds(&statistics.value, "stemming_seconds", stemming_seconds) &&
        append_seconds(&statistics.value, "matching_seconds", matching_seconds) &&
        append_u64(&cache.value, "hits", cache_hits_) &&
        append_u64(&cache.value, "misses", cache_misses_) &&
        append_u64(&cache.value, "maxsize", cache_size_) &&
        BSON_APPEND_DOCUMENT(&statistics.value, "cache", &cache.value) &&
        BSON_APPEND_DOCUMENT(&statistics.value, "sources", &sources.value) &&
        BSON_APPEND_DOCUMENT(&result.value, "statistics", &statistics.value) &&
        BSON_APPEND_DOCUMENT(&result.value, "examples", &examples.value));

    JsonDocument queries_json;
    for (size_t i = 0; i < queries; ++i) {
        const auto& query = prepared[i];
        JsonDocument row;
        require_json(BSON_APPEND_UTF8(&row.value, "id", query.id) &&
                     BSON_APPEND_UTF8(&row.value, "query", query.text));
        for (size_t mode = 0; mode < 2; ++mode) {
            JsonDocument terms, matches_json, hits;
            for (size_t j = 0; j < query.count[mode]; ++j) {
                char key[24];
                snprintf(key, sizeof key, "%zu", j);
                require_json(BSON_APPEND_UTF8(&terms.value, key, terms_.text(query.terms[mode][j])));
            }
            const auto& matches = query.modes[mode];
            for (size_t j = 0; j < matches.stored; ++j) {
                const auto& h = matches.hits[j];
                JsonDocument hit;
                char key[24];
                snprintf(key, sizeof key, "%zu", j);
                require_json(
                    BSON_APPEND_UTF8(&hit.value, "id", h.id) &&
                    BSON_APPEND_UTF8(&hit.value, "title", h.title) &&
                    BSON_APPEND_UTF8(&hit.value, "url", h.url) &&
                    BSON_APPEND_UTF8(&hit.value, "source", h.source) &&
                    BSON_APPEND_DOCUMENT(&hits.value, key, &hit.value));
            }
            require_json(
                BSON_APPEND_ARRAY(&row.value, mode ? "stems" : "tokens", &terms.value) &&
                append_u64(&matches_json.value, "count", matches.count) &&
                BSON_APPEND_ARRAY(&matches_json.value, "hits", &hits.value) &&
                BSON_APPEND_DOCUMENT(&row.value, mode ? "stemmed" : "baseline", &matches_json.value));
        }
        char key[24];
        snprintf(key, sizeof key, "%zu", i);
        require_json(BSON_APPEND_DOCUMENT(&queries_json.value, key, &row.value));
    }
    require_json(BSON_APPEND_ARRAY(&result.value, "queries", &queries_json.value));
    if (!write_bson_json(out, result.value, pretty ? JsonFormat::pretty : JsonFormat::compact))
        throw "cannot write JSON output";
}
}
