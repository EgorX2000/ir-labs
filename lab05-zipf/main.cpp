#include <bson/bson.h>
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "corpus.h"
#include "frequencies.h"
#include "json_format.h"
#include "tokenizer.h"

namespace {
struct Options {
    const wchar_t* config = L"../../lab02-robot/configs/full.yaml";
    const wchar_t* destination = L"results/cpp";
    ReadOptions read;
    int64_t progress = 1000;
    bool pretty = false;
};
struct Utf8 {
    explicit Utf8(const wchar_t* path) : value(to_utf8(path)) {}
    ~Utf8() { free(value); }
    Utf8(const Utf8&) = delete;
    char* value;
};
struct Ranked {
    const Term** values;
    ~Ranked() { free(values); }
};
struct Reader {
    CorpusReader* value;
    ~Reader() {
        if (value) close_documents(value);
    }
};
struct Mongo {
    Mongo() { init_corpus(); }
    ~Mongo() { cleanup_corpus(); }
};
struct Json {
    bson_t value;
    Json() { bson_init(&value); }
    ~Json() { bson_destroy(&value); }
};

bool uint_arg(const wchar_t* str, int64_t& result) {
    if (!*str) return false;
    for (const wchar_t* p = str; *p; ++p)
        if (*p < L'0' || *p > L'9') return false;
    errno = 0;
    result = wcstoll(str, nullptr, 10);
    return errno != ERANGE;
}

double seconds() {
    LARGE_INTEGER counter{}, frequency{};
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(counter.QuadPart) /
           static_cast<double>(frequency.QuadPart);
}

void timestamp(char (&out)[32]) {
    SYSTEMTIME t{};
    GetSystemTime(&t);
    snprintf(out, sizeof out, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
             unsigned(t.wYear), unsigned(t.wMonth), unsigned(t.wDay),
             unsigned(t.wHour), unsigned(t.wMinute), unsigned(t.wSecond),
             unsigned(t.wMilliseconds));
}

int fail(const char* message) {
    fprintf(stderr, "Ошибка: %s\n", message);
    return 1;
}

bool append_u64(bson_t* object, const char* key, uint64_t number) {
    // JSON metadata uses BSON signed int64; reject out-of-range values.
    return number <= INT64_MAX &&
           bson_append_int64(object, key, -1, static_cast<int64_t>(number));
}

struct RunStats {
    uint64_t documents = 0;
    uint64_t input_bytes = 0;
    double counting_seconds = 0;
    char digest[65]{};
    char started[32]{};
    char finished[32]{};
};

bool count_documents(CorpusReader* reader, TermTable& frequencies,
                     TermTable& sources, RunStats& stats, int64_t progress,
                     char (&error)[512]) {
    CorpusDigest digest;
    if (!digest.start()) {
        snprintf(error, sizeof error, "Не удалось начать SHA-256");
        return false;
    }
    Document document{};
    int status;
    while ((status = next_document(reader, document, error)) > 0) {
        const char* source =
            document.source && *document.source ? document.source : "unknown";
        if (stats.documents == UINT64_MAX ||
            stats.input_bytes > UINT64_MAX - document.text_bytes ||
            !sources.add(source, strlen(source)) ||
            !digest.update(document.id, document.text, document.text_bytes)) {
            snprintf(error, sizeof error, "Ошибка подсчёта входа или SHA-256");
            return false;
        }
        ++stats.documents;
        stats.input_bytes += document.text_bytes;
        const double started = seconds();
        if (!count_text(frequencies, document.text, document.text_bytes)) {
            snprintf(error, sizeof error,
                     "Токенизация/подсчёт не удались: документ %.100s "
                     "(UTF-8, память или переполнение)",
                     document.id);
            return false;
        }
        stats.counting_seconds += seconds() - started;
        if (progress &&
            stats.documents % static_cast<uint64_t>(progress) == 0) {
            fprintf(stderr, "Обработано статей: %" PRIu64 "\n",
                    stats.documents);
            fflush(stderr);
        }
    }
    if (status < 0) return false;
    if (!digest.hexdigest(stats.digest)) {
        snprintf(error, sizeof error, "Не удалось завершить SHA-256");
        return false;
    }
    return true;
}

bool write_summary(FILE* out, const char* config, const char* database,
                   const Options& options, const RunStats& s,
                   const TermTable& sources, const Term* const* ranked,
                   size_t size, const Description& d, double read_seconds,
                   double sort_seconds) {
    char unicode[16]{};
    unicode_version(unicode);
    Json doc, source_counts, filter, projection, bands, top;
    bson_t* obj = &doc.value;
    Ranked source_entries{sources.entries()};
    if (!source_entries.values) return false;
    for (size_t i = 0; i < sources.size(); ++i) {
        const Term& term = *source_entries.values[i];
        if (!append_u64(&source_counts.value, term.text, term.count))
            return false;
    }
    const char* fields[] = {"_id", "url", "source", "title", "text"};
    for (const char* field : fields) {
        if (!BSON_APPEND_INT32(&projection.value, field, 1)) return false;
    }
    for (size_t i = 0; i < d.band_count; ++i) {
        const Band& band = d.bands[i];
        char key[16];
        snprintf(key, sizeof key, "%u", static_cast<unsigned>(i));
        Json row;
        if (!append_u64(&row.value, "first_rank", band.first_rank) ||
            !append_u64(&row.value, "last_rank", band.last_rank) ||
            !BSON_APPEND_DOUBLE(&row.value, "median_ratio",
                                band.median_ratio) ||
            !BSON_APPEND_DOUBLE(&row.value, "within_factor_two",
                                band.within_factor_two) ||
            !BSON_APPEND_DOCUMENT(&bands.value, key, &row.value))
            return false;
    }
    for (size_t i = 0; i < size && i < 10; ++i) {
        char key[16];
        snprintf(key, sizeof key, "%u", static_cast<unsigned>(i));
        Json row;
        if (!BSON_APPEND_UTF8(&row.value, "0", ranked[i]->text) ||
            !append_u64(&row.value, "1", ranked[i]->count) ||
            !BSON_APPEND_ARRAY(&top.value, key, &row.value))
            return false;
    }
    const bool ok =
        append_u64(obj, "documents", s.documents) &&
        append_u64(obj, "tokens", d.tokens) &&
        append_u64(obj, "input_bytes", s.input_bytes) &&
        append_u64(obj, "terms", size) && append_u64(obj, "zipf_k", d.k) &&
        BSON_APPEND_UTF8(obj, "zipf_k_method", "frequency_at_rank_1") &&
        append_u64(obj, "singletons", d.singletons) &&
        BSON_APPEND_DOUBLE(obj, "singleton_share",
                           double(d.singletons) / double(size)) &&
        (d.first_singleton_rank
             ? append_u64(obj, "first_singleton_rank", d.first_singleton_rank)
             : BSON_APPEND_NULL(obj, "first_singleton_rank")) &&
        BSON_APPEND_UTF8(obj, "corpus_sha256", s.digest) &&
        BSON_APPEND_UTF8(obj, "started_at", s.started) &&
        BSON_APPEND_UTF8(obj, "reading_finished_at", s.finished) &&
        BSON_APPEND_DOUBLE(obj, "read_and_count_seconds", read_seconds) &&
        BSON_APPEND_DOUBLE(obj, "tokenization_and_counting_seconds",
                           s.counting_seconds) &&
        BSON_APPEND_DOUBLE(obj, "sort_seconds", sort_seconds) &&
        BSON_APPEND_UTF8(obj, "config", config) &&
        BSON_APPEND_UTF8(obj, "database", database) &&
        BSON_APPEND_UTF8(obj, "collection", collection_name) &&
        BSON_APPEND_UTF8(&filter.value, "status", accepted_status) &&
        BSON_APPEND_DOCUMENT(obj, "filter", &filter.value) &&
        BSON_APPEND_DOCUMENT(obj, "projection", &projection.value) &&
        BSON_APPEND_UTF8(obj, "sort", "_id ASC") &&
        BSON_APPEND_INT64(obj, "limit", options.read.limit) &&
        BSON_APPEND_INT32(obj, "batch_size", options.read.batch_size) &&
        BSON_APPEND_UTF8(obj, "tokenizer_version", token_rules) &&
        BSON_APPEND_UTF8(obj, "unicode_version", unicode) &&
        BSON_APPEND_UTF8(obj, "compiler", __VERSION__) &&
        BSON_APPEND_UTF8(obj, "build_config", MAI_BUILD_CONFIG) &&
        BSON_APPEND_UTF8(obj, "build_flags", MAI_BUILD_FLAGS) &&
        BSON_APPEND_UTF8(
            obj, "dependencies",
            "MongoDB C Driver 2.1.2; LibYAML 0.2.5; Windows ICU") &&
        BSON_APPEND_ARRAY(obj, "rank_bands", &bands.value) &&
        BSON_APPEND_ARRAY(obj, "top_terms", &top.value) &&
        BSON_APPEND_DOCUMENT(obj, "sources", &source_counts.value);
    return ok && write_bson_json(out, *obj, JsonFormat::pretty) &&
           (!options.pretty || (write_bson_json(stdout, *obj, JsonFormat::pretty) &&
                                fflush(stdout) == 0));
}

int run(const Options& options) {
    Utf8 config(options.config), destination(options.destination);
    if (!config.value || !destination.value)
        return fail("Не удалось декодировать путь.");
    const auto attributes = GetFileAttributesW(options.destination);
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        !(attributes & FILE_ATTRIBUTE_DIRECTORY))
        return fail("Сначала создайте каталог --output.");

    char error[512]{};
    Mongo mongo;
    TermTable table, sources;
    RunStats stats;
    double read_seconds;
    char* database = nullptr;
    {
        timestamp(stats.started);
        const double start = seconds();
        Reader reader{open_documents(config.value, options.read, error)};
        if (!reader.value) return fail(error);
        if (!count_documents(reader.value, table, sources, stats,
                             options.progress, error))
            return fail(error);
        database = _strdup(database_name(reader.value));
        timestamp(stats.finished);
        read_seconds = seconds() - start;
    }
    // The DB name belongs to the reader. A local owner keeps the copy alive.
    struct OwnDatabase {
        char* name;
        ~OwnDatabase() { free(name); }
    } db{database};
    if (!database) return fail("Не удалось скопировать имя БД.");
    if (!table.size()) return fail("В выбранных статьях нет токенов.");

    const double start = seconds();
    Ranked ranked{rank_terms(table)};
    const double sort_seconds = seconds() - start;
    Description description{};
    if (!describe(ranked.values, table.size(), description) ||
        description.tokens != table.total())
        return fail("Не удалось вычислить или сверить статистику частот.");

    char path[8192];
    auto open_output = [&](const char* name) -> FILE* {
        const int n =
            snprintf(path, sizeof path, "%s/%s", destination.value, name);
        return n >= 0 && static_cast<size_t>(n) < sizeof path
                   ? fopen_utf8(path, L"wb")
                   : nullptr;
    };
    FILE* csv = open_output("frequencies.csv");
    if (!csv) return fail("Не удалось открыть frequencies.csv.");
    const bool csv_ok =
        write_table(csv, ranked.values, table.size(), description.k);
    if (fclose(csv) != 0 || !csv_ok)
        return fail("Ошибка записи frequencies.csv.");
    FILE* json = open_output("summary.json");
    if (!json) return fail("Не удалось открыть summary.json.");
    const bool json_ok = write_summary(
        json, config.value, database, options, stats, sources, ranked.values,
        table.size(), description, read_seconds, sort_seconds);
    if (fclose(json) != 0 || !json_ok)
        return fail("Ошибка записи summary.json.");

    if (!options.pretty)
        printf("Статей: %" PRIu64 "; токенов: %" PRIu64 "; терминов: %zu\n",
               stats.documents, description.tokens, table.size());
    return 0;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    Options options;
    for (int i = 1; i < argc; ++i) {
        const wchar_t* key = argv[i];
        if (wcscmp(key, L"--help") == 0) {
            puts(
                "zipf [--config YAML] [--output DIR] [--limit N] [--batch-size "
                "N] [--progress N] [--pretty]\n"
                "  --pretty also prints summary.json to stdout.");
            return 0;
        }
        if (wcscmp(key, L"--pretty") == 0) {
            options.pretty = true;
            continue;
        }
        if (++i == argc) return fail("Отсутствует значение параметра.");
        const wchar_t* value = argv[i];
        if (wcscmp(key, L"--config") == 0)
            options.config = value;
        else if (wcscmp(key, L"--output") == 0)
            options.destination = value;
        else if (wcscmp(key, L"--limit") == 0) {
            if (!uint_arg(value, options.read.limit))
                return fail("Нужен limit >= 0.");
        } else if (wcscmp(key, L"--batch-size") == 0) {
            int64_t number = 0;
            if (!uint_arg(value, number) || !number || number > INT32_MAX)
                return fail("Нужен batch-size от 1 до INT32_MAX.");
            options.read.batch_size = static_cast<int32_t>(number);
        } else if (wcscmp(key, L"--progress") == 0) {
            if (!uint_arg(value, options.progress))
                return fail("Нужен progress >= 0.");
        } else
            return fail("Неизвестный параметр. См. --help.");
    }
    return run(options);
}
