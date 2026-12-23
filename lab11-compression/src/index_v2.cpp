#include "index_v2.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>

#include "terms.h"
#include "tokenizer.h"

namespace labv2 {
namespace {

void put_u32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
}

void put_u64(std::vector<uint8_t>& out, uint64_t value) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFFu));
}

void put_f64(std::vector<uint8_t>& out, double value) {
    uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "unexpected double size");
    std::memcpy(&bits, &value, sizeof(bits));
    put_u64(out, bits);
}

uint32_t get_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t get_u64(const uint8_t* p) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<uint64_t>(p[i]) << (8 * i);
    return value;
}

double get_f64(const uint8_t* p) {
    const uint64_t bits = get_u64(p);
    double value = 0.0;
    static_assert(sizeof(bits) == sizeof(value), "unexpected double size");
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool checked_end(uint64_t offset, uint64_t length, uint64_t limit) {
    return offset <= limit && length <= limit - offset;
}

struct Cursor {
    const uint8_t* data;
    size_t size;
    size_t pos = 0;
    bool ok = true;

    bool need(size_t n) {
        if (!ok || n > size - pos) {
            ok = false;
            return false;
        }
        return true;
    }
    uint32_t u32() {
        if (!need(4)) return 0;
        const uint32_t value = get_u32(data + pos);
        pos += 4;
        return value;
    }
    uint64_t u64() {
        if (!need(8)) return 0;
        const uint64_t value = get_u64(data + pos);
        pos += 8;
        return value;
    }
    double f64() {
        if (!need(8)) return 0.0;
        const double value = get_f64(data + pos);
        pos += 8;
        return value;
    }
    std::string str() {
        const uint32_t length = u32();
        if (!ok || !need(length)) {
            ok = false;
            return {};
        }
        std::string value(reinterpret_cast<const char*>(data + pos), length);
        pos += length;
        return value;
    }
};

struct BuilderTerm {
    std::vector<Posting> postings;
};

struct TokenContext {
    lab::Terms* terms;
    uint32_t doc;
    uint64_t tokens;
    std::vector<uint32_t> touched;
};

bool token_sink(void* context, const char* text, size_t bytes, size_t) {
    auto* state = static_cast<TokenContext*>(context);
    const uint32_t id = state->terms->intern(text, bytes);
    auto& entry = state->terms->entry(id);
    if (entry.last_doc != state->doc) {
        entry.last_doc = state->doc;
        entry.tf = 1;
        ++entry.df;
        state->touched.push_back(id);
    } else {
        ++entry.tf;
    }
    ++state->tokens;
    return true;
}

bool write_file(const std::string& path, const std::vector<uint8_t>& data, std::string& error) {
    std::error_code code;
    const std::filesystem::path native = std::filesystem::u8path(path);
    std::ofstream output(native, std::ios::binary | std::ios::trunc);
    if (!output) {
        error = "cannot open output index";
        return false;
    }
    if (!data.empty()) {
        output.write(reinterpret_cast<const char*>(data.data()),
                     static_cast<std::streamsize>(data.size()));
    }
    output.close();
    if (!output) {
        error = "cannot write output index";
        return false;
    }
    (void)code;
    return true;
}

}  // namespace

const DocInfo& IndexV2::document(uint32_t doc_id) const {
    if (doc_id >= docs_.size()) throw "document id out of range";
    return docs_[doc_id];
}

bool IndexV2::find_term(const std::string& text, uint32_t& term_id) const {
    const auto it = lookup_.find(text);
    if (it == lookup_.end()) return false;
    term_id = it->second;
    return true;
}

uint32_t IndexV2::term_df(uint32_t term_id) const {
    if (term_id >= terms_.size()) throw "term id out of range";
    return terms_[term_id].df;
}

const std::string& IndexV2::term_text(uint32_t term_id) const {
    if (term_id >= terms_.size()) throw "term id out of range";
    return terms_[term_id].text;
}

double IndexV2::idf(uint32_t term_id) const {
    const uint32_t df = term_df(term_id);
    if (!df || !doc_count()) return 0.0;
    return std::log2(static_cast<double>(doc_count()) / static_cast<double>(df));
}

void IndexV2::postings(uint32_t term_id, std::vector<Posting>& out) const {
    out.clear();
    if (term_id >= terms_.size()) throw "term id out of range";
    const TermInfo& term = terms_[term_id];
    const uint8_t* base = bytes_.data() + term.postings_offset;
    uint64_t doc = 0;
    out.reserve(term.df);
    for (uint32_t i = 0; i < term.df; ++i) {
        const uint32_t delta = get_u32(base + 8ull * i);
        const uint32_t tf = get_u32(base + 8ull * i + 4);
        doc += delta;
        out.push_back({static_cast<uint32_t>(doc), tf});
    }
}

bool IndexV2::load(const std::string& path, std::string& error) {
    bytes_.clear();
    docs_.clear();
    terms_.clear();
    lookup_.clear();
    flags_ = 0;
    total_tokens_ = 0;
    total_postings_ = 0;
    average_doc_length_ = 0.0;

    const std::filesystem::path native = std::filesystem::u8path(path);
    std::ifstream input(native, std::ios::binary | std::ios::ate);
    if (!input) {
        error = "cannot open index";
        return false;
    }
    const std::streamoff file_size = input.tellg();
    if (file_size < static_cast<std::streamoff>(kHeaderBytes)) {
        error = "index too small";
        return false;
    }
    bytes_.resize(static_cast<size_t>(file_size));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes_.data()), file_size);
    if (!input) {
        error = "cannot read index";
        return false;
    }

    const uint8_t* data = bytes_.data();
    const uint64_t size = bytes_.size();
    const uint32_t magic = get_u32(data);
    const uint32_t version = get_u32(data + 4);
    const uint32_t header_bytes = get_u32(data + 8);
    if (magic != kIndexMagic) {
        error = "bad index magic";
        return false;
    }
    if (version != kIndexVersion) {
        error = "unsupported index version";
        return false;
    }
    if (header_bytes < kHeaderBytes || header_bytes > size) {
        error = "bad header size";
        return false;
    }

    flags_ = get_u32(data + 12);
    const uint32_t doc_count = get_u32(data + 16);
    const uint32_t term_count = get_u32(data + 20);
    total_tokens_ = get_u64(data + 24);
    total_postings_ = get_u64(data + 32);
    average_doc_length_ = get_f64(data + 40);
    const uint64_t docs_offset = get_u64(data + 48);
    const uint64_t arena_offset = get_u64(data + 56);
    const uint64_t terms_offset = get_u64(data + 64);
    const uint64_t postings_offset = get_u64(data + 72);
    const uint64_t declared_bytes = get_u64(data + 80);

    if (declared_bytes != size) {
        error = "index size mismatch";
        return false;
    }
    if (docs_offset != header_bytes || arena_offset < docs_offset || terms_offset < arena_offset ||
        postings_offset < terms_offset) {
        error = "bad section offsets";
        return false;
    }
    const uint64_t dictionary_bytes =
        static_cast<uint64_t>(term_count) * static_cast<uint64_t>(kDictionaryEntryBytes);
    if (!checked_end(terms_offset, dictionary_bytes, postings_offset)) {
        error = "bad dictionary bounds";
        return false;
    }
    if (postings_offset > size || total_postings_ > (size - postings_offset) / 8ull) {
        error = "bad postings bounds";
        return false;
    }

    docs_.reserve(doc_count);
    Cursor docs{data, static_cast<size_t>(arena_offset), static_cast<size_t>(docs_offset)};
    for (uint32_t i = 0; i < doc_count; ++i) {
        DocInfo doc;
        doc.id = docs.str();
        doc.title = docs.str();
        doc.url = docs.str();
        doc.length = docs.u32();
        doc.norm = docs.f64();
        if (!docs.ok || !std::isfinite(doc.norm) || doc.norm < 0.0) {
            error = "truncated documents";
            return false;
        }
        docs_.push_back(std::move(doc));
    }
    if (docs.pos != arena_offset) {
        error = "document section size mismatch";
        return false;
    }

    const uint64_t arena_bytes = terms_offset - arena_offset;
    terms_.reserve(term_count);
    lookup_.reserve(term_count * 2 + 1);
    Cursor dict{data, static_cast<size_t>(postings_offset), static_cast<size_t>(terms_offset)};
    uint64_t df_sum = 0;
    for (uint32_t i = 0; i < term_count; ++i) {
        TermInfo term;
        const uint32_t arena_relative = dict.u32();
        const uint32_t text_bytes = dict.u32();
        term.df = dict.u32();
        (void)dict.u32();  // reserved
        term.postings_offset = dict.u64();
        if (!dict.ok || !checked_end(arena_relative, text_bytes, arena_bytes) ||
            term.df > doc_count ||
            !checked_end(term.postings_offset, static_cast<uint64_t>(term.df) * 8ull, size)) {
            error = "bad dictionary entry";
            return false;
        }
        term.text.assign(reinterpret_cast<const char*>(data + arena_offset + arena_relative),
                         text_bytes);
        if (term.postings_offset < postings_offset) {
            error = "bad posting offset";
            return false;
        }
        df_sum += term.df;
        lookup_.emplace(term.text, i);
        terms_.push_back(std::move(term));
    }
    if (dict.pos != postings_offset || df_sum != total_postings_) {
        error = "dictionary/postings size mismatch";
        return false;
    }

    uint64_t seen_postings = 0;
    for (uint32_t i = 0; i < term_count; ++i) {
        const TermInfo& term = terms_[i];
        const uint8_t* base = data + term.postings_offset;
        uint64_t doc = 0;
        for (uint32_t j = 0; j < term.df; ++j) {
            doc += get_u32(base + 8ull * j);
            const uint32_t tf = get_u32(base + 8ull * j + 4);
            if (doc >= doc_count || tf == 0) {
                error = "invalid posting";
                return false;
            }
        }
        seen_postings += term.df;
    }
    if (seen_postings != total_postings_) {
        error = "posting count mismatch";
        return false;
    }

    error.clear();
    return true;
}

bool build_index(const std::vector<DocumentInput>& documents, const std::string& path,
                 uint32_t flags, IndexStats& stats, std::string& error) {
    stats = {};
    if (documents.size() > std::numeric_limits<uint32_t>::max()) {
        error = "too many documents";
        return false;
    }

    try {
        lab::Terms terms;
        std::vector<BuilderTerm> postings(1);
        std::vector<DocInfo> docs;
        docs.reserve(documents.size());

        uint64_t total_tokens = 0;
        uint64_t total_postings = 0;
        uint64_t input_bytes = 0;

        for (size_t i = 0; i < documents.size(); ++i) {
            const DocumentInput& input_doc = documents[i];
            if (i > std::numeric_limits<uint32_t>::max()) {
                error = "too many documents";
                return false;
            }
            TokenContext context{&terms, static_cast<uint32_t>(i), 0, {}};
            context.touched.reserve(1024);
            if (!iter_tokens(input_doc.text.data(), input_doc.text.size(), token_sink, &context)) {
                error = "invalid UTF-8 in document " + input_doc.id;
                return false;
            }

            if (postings.size() <= terms.count()) postings.resize(terms.count() + 1);
            double sum_squares = 0.0;
            for (const uint32_t id : context.touched) {
                const auto& entry = terms.entry(id);
                const double weight =
                    entry.tf ? 1.0 + std::log2(static_cast<double>(entry.tf)) : 0.0;
                sum_squares += weight * weight;
                postings[id].postings.push_back(
                    {static_cast<uint32_t>(i), static_cast<uint32_t>(entry.tf)});
                ++total_postings;
            }

            DocInfo doc;
            doc.id = input_doc.id;
            doc.title = input_doc.title;
            doc.url = input_doc.url;
            doc.length = static_cast<uint32_t>(context.tokens);
            doc.norm = std::sqrt(sum_squares);
            docs.push_back(std::move(doc));
            total_tokens += context.tokens;
            input_bytes += input_doc.text.size();
        }

        const uint32_t term_count = terms.count();
        uint64_t docs_bytes = 0;
        for (const DocInfo& doc : docs) {
            docs_bytes += 4ull + doc.id.size() + 4ull + doc.title.size() + 4ull + doc.url.size() +
                          4ull + 8ull;
        }
        uint64_t arena_bytes = 0;
        std::vector<uint32_t> term_offsets(static_cast<size_t>(term_count) + 1, 0);
        for (uint32_t id = 1; id <= term_count; ++id) {
            term_offsets[id] = static_cast<uint32_t>(arena_bytes);
            arena_bytes += terms.entry(id).bytes;
        }

        const uint64_t docs_offset = kHeaderBytes;
        const uint64_t arena_offset = docs_offset + docs_bytes;
        const uint64_t terms_offset = arena_offset + arena_bytes;
        const uint64_t postings_offset =
            terms_offset + static_cast<uint64_t>(term_count) * kDictionaryEntryBytes;
        const uint64_t file_bytes = postings_offset + total_postings * 8ull;

        std::vector<uint8_t> out;
        out.reserve(static_cast<size_t>(file_bytes));
        put_u32(out, kIndexMagic);
        put_u32(out, kIndexVersion);
        put_u32(out, kHeaderBytes);
        put_u32(out, flags);
        put_u32(out, static_cast<uint32_t>(docs.size()));
        put_u32(out, term_count);
        put_u64(out, total_tokens);
        put_u64(out, total_postings);
        put_f64(out, docs.empty() ? 0.0
                                  : static_cast<double>(total_tokens) /
                                        static_cast<double>(docs.size()));
        put_u64(out, docs_offset);
        put_u64(out, arena_offset);
        put_u64(out, terms_offset);
        put_u64(out, postings_offset);
        put_u64(out, file_bytes);
        put_u64(out, 0);  // reserved

        for (const DocInfo& doc : docs) {
            put_u32(out, static_cast<uint32_t>(doc.id.size()));
            out.insert(out.end(), doc.id.begin(), doc.id.end());
            put_u32(out, static_cast<uint32_t>(doc.title.size()));
            out.insert(out.end(), doc.title.begin(), doc.title.end());
            put_u32(out, static_cast<uint32_t>(doc.url.size()));
            out.insert(out.end(), doc.url.begin(), doc.url.end());
            put_u32(out, doc.length);
            put_f64(out, doc.norm);
        }

        for (uint32_t id = 1; id <= term_count; ++id) {
            const auto& entry = terms.entry(id);
            const char* text = terms.text(id);
            out.insert(out.end(), text, text + entry.bytes);
        }

        uint64_t posting_offset = postings_offset;
        for (uint32_t id = 1; id <= term_count; ++id) {
            const auto& entry = terms.entry(id);
            put_u32(out, term_offsets[id]);
            put_u32(out, entry.bytes);
            put_u32(out, entry.df);
            put_u32(out, 0);
            put_u64(out, posting_offset);
            posting_offset += static_cast<uint64_t>(entry.df) * 8ull;
        }

        for (uint32_t id = 1; id <= term_count; ++id) {
            uint32_t previous = 0;
            bool first = true;
            for (const Posting& posting : postings[id].postings) {
                const uint32_t delta = first ? posting.doc : posting.doc - previous;
                put_u32(out, delta);
                put_u32(out, posting.tf);
                previous = posting.doc;
                first = false;
            }
        }

        if (out.size() != file_bytes) {
            error = "internal index size mismatch";
            return false;
        }
        if (!write_file(path, out, error)) return false;

        stats.documents = static_cast<uint32_t>(docs.size());
        stats.terms = term_count;
        stats.tokens = total_tokens;
        stats.postings = total_postings;
        stats.input_bytes = input_bytes;
        stats.file_bytes = file_bytes;
        stats.average_document_length = docs.empty()
                                            ? 0.0
                                            : static_cast<double>(total_tokens) /
                                                  static_cast<double>(docs.size());
        error.clear();
        return true;
    } catch (const char* message) {
        error = message;
        return false;
    } catch (const std::bad_alloc&) {
        error = "not enough memory";
        return false;
    }
}

}  // namespace labv2
