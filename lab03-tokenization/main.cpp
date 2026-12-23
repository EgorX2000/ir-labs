#include "corpus.h"
#include "json_format.h"
#include "tokenizer.h"

#include <mongoc/mongoc.h>
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {
struct String {
    explicit String(const wchar_t* wide) : value(to_utf8(wide)) {}
    ~String() { free(value); }
    String(const String&) = delete;
    String& operator=(const String&) = delete;
    char* value;
};
struct Bson {
    bson_t data = BSON_INITIALIZER;
    ~Bson() { bson_destroy(&data); }
};
struct Reader {
    CorpusReader* value;
    ~Reader() { close_documents(value); }
};
struct File {
    FILE* value;
    ~File() { if (value && value != stdout) fclose(value); }
};

struct Timer {
    static LONGLONG now() {
        LARGE_INTEGER x;
        QueryPerformanceCounter(&x);
        return x.QuadPart;
    }
    static double seconds(LONGLONG count) {
        LARGE_INTEGER hz;
        QueryPerformanceFrequency(&hz);
        return static_cast<double>(count) / static_cast<double>(hz.QuadPart);
    }
};

void utc_now(char (&out)[32]) {
    SYSTEMTIME t;
    GetSystemTime(&t);
    snprintf(out, sizeof(out), "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
             t.wYear + 0u, t.wMonth + 0u, t.wDay + 0u, t.wHour + 0u,
             t.wMinute + 0u, t.wSecond + 0u, t.wMilliseconds + 0u);
}

int failure(const char* message) {
    fprintf(stderr, "Error: %s\n", message);
    return 1;
}

bool write_summary(const char* path, const bson_t& object, bool pretty) {
    if (!path) {
        const auto format = pretty ? JsonFormat::pretty : JsonFormat::compact;
        return write_bson_json(stdout, object, format) && fflush(stdout) == 0;
    }

    // Publish completed JSON only, in the same directory as the destination.
    const size_t n = strlen(path);
    char* temp = static_cast<char*>(malloc(n + 5));
    if (!temp) return false;
    memcpy(temp, path, n);
    memcpy(temp + n, ".tmp", 5);
    FILE* file = fopen_utf8(temp, L"wb");
    bool ok = false;
    if (file) {
        ok = write_bson_json(file, object, JsonFormat::pretty);
        if (fclose(file) != 0) ok = false;
    }
    const int a = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, temp, -1, nullptr, 0);
    const int b = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
    auto* wide = a && b ? static_cast<wchar_t*>(malloc(sizeof(wchar_t) * (static_cast<size_t>(a) + b))) : nullptr;
    if (wide) {
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, temp, -1, wide, a);
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide + a, b);
        if (ok) ok = MoveFileExW(wide, wide + a, MOVEFILE_REPLACE_EXISTING) != 0;
        if (!ok) DeleteFileW(wide);
        free(wide);
    } else {
        ok = false;
    }
    free(temp);
    return ok;
}

bool append_tokens(bson_t* parent, const char* name, const TokenBuffer& tokens) {
    bson_t array;
    if (!BSON_APPEND_ARRAY_BEGIN(parent, name, &array)) return false;
    bool ok = true;
    for (size_t i = 0; i < tokens.size() && ok; ++i) {
        char index[24];
        snprintf(index, sizeof(index), "%zu", i);
        const Token t = tokens.at(i);
        ok = bson_append_utf8(&array, index, -1, t.data, static_cast<int>(t.bytes));
    }
    return bson_append_array_end(parent, &array) && ok;
}

bool write_tokens(FILE* out, const char* id, const TokenBuffer& tokens) {
    Bson result;
    if (id && !BSON_APPEND_UTF8(&result.data, "id", id)) return false;
    return append_tokens(&result.data, "tokens", tokens) &&
           write_bson_json(out, result.data, JsonFormat::compact);
}

// Read test frames (JSON objects with a text string, one per line). The corpus
// branch never uses stdin or a corpus file. fread/cursor input stays UTF-8.
int process_stdin() {
    char* line = nullptr;
    size_t cap = 0, n = 0;
    int status = 0;
    TokenBuffer tokens;

    for (;;) {
        const int ch = fgetc(stdin);
        if (ch != EOF && ch != '\n') {
            if (n >= 32u * 1024 * 1024) { status = failure("Test frame exceeds 32 MiB"); break; }
            if (n == cap) {
                const size_t new_cap = cap ? cap * 2 : 4096;
                auto* larger = static_cast<char*>(realloc(line, new_cap));
                if (!larger) { status = failure("Cannot allocate test frame"); break; }
                line = larger;
                cap = new_cap;
            }
            line[n++] = static_cast<char>(ch);
            continue;
        }
        if (ch == EOF && ferror(stdin)) { status = failure("Cannot read stdin"); break; }
        if (ch == EOF && n == 0) break;
        bson_error_t error;
        bson_t* frame = bson_new_from_json(reinterpret_cast<const uint8_t*>(line),
                                          static_cast<ssize_t>(n), &error);
        if (!frame) { status = failure("Expected one JSON object per test line"); break; }
        bson_iter_t it;
        const bool valid = bson_iter_init_find(&it, frame, "text") && BSON_ITER_HOLDS_UTF8(&it);
        uint32_t bytes = 0;
        const char* text = valid ? bson_iter_utf8(&it, &bytes) : nullptr;
        const bool ok = valid && tokens.tokenize(text, bytes) && write_tokens(stdout, nullptr, tokens);
        bson_destroy(frame);
        if (!ok) { status = failure("Invalid test text, or cannot write tokens"); break; }
        n = 0;
        if (ch == EOF) break;
    }
    free(line);
    return status || fflush(stdout) != 0 ? 1 : 0;
}

struct Source {
    char* name;
    int64_t count;
    Source* next;
};

struct Totals {
    int64_t documents = 0, input_bytes = 0, tokens = 0, token_characters = 0;
    LONGLONG token_ticks = 0;
    Source* sources = nullptr;
    CorpusDigest digest;
    ~Totals() {
        while (sources) {
            auto* item = sources;
            sources = item->next;
            bson_free(item->name);
            bson_free(item);
        }
    }

    bool add(const Document& doc, const TokenBuffer& list) {
        ++documents;
        input_bytes += static_cast<int64_t>(doc.text_bytes);
        tokens += static_cast<int64_t>(list.size());
        for (size_t i = 0; i < list.size(); ++i)
            token_characters += static_cast<int64_t>(list.at(i).code_points);

        Source* item = sources;
        while (item && strcmp(item->name, doc.source)) item = item->next;
        if (!item) {
            item = static_cast<Source*>(bson_malloc0(sizeof(Source)));
            item->name = bson_strdup(doc.source);
            item->next = sources;
            sources = item;
        }
        ++item->count;
        return digest.update(doc.id, doc.text, doc.text_bytes);
    }
};

struct Example {
    const char* expression;
    const char* kind;
    bool found = false;
};

bool collect_cases(const Document& doc, Example* examples, size_t count, bson_t* array) {
    TokenBuffer extracted;
    for (size_t i = 0; i < count; ++i) {
        auto& entry = examples[i];
        if (entry.found) continue;
        const auto* match = strstr(doc.text, entry.expression);
        if (!match) continue;
        const size_t n = strlen(entry.expression);
        const size_t offset = static_cast<size_t>(match - doc.text);
        const size_t start = offset > 64 ? offset - 64 : 0;
        size_t end = offset + n + 64;
        if (end > doc.text_bytes) end = doc.text_bytes;
        size_t begin = start;
        const auto continuation = [](char c) { return (static_cast<unsigned char>(c) & 0xc0) == 0x80; };
        while (begin < offset && continuation(doc.text[begin])) ++begin;
        while (end < doc.text_bytes && continuation(doc.text[end])) ++end;
        if (!extracted.tokenize(match, n)) return false;
        bson_t fragment;
        BSON_APPEND_DOCUMENT_BEGIN(array, entry.kind, &fragment);
        BSON_APPEND_UTF8(&fragment, "id", doc.id);
        BSON_APPEND_UTF8(&fragment, "url", doc.url);
        BSON_APPEND_UTF8(&fragment, "source", doc.source);
        BSON_APPEND_UTF8(&fragment, "expression", entry.expression);
        bson_append_utf8(&fragment, "context", -1, doc.text + begin, static_cast<int>(end - begin));
        const bool ok = append_tokens(&fragment, "tokens", extracted);
        if (!bson_append_document_end(array, &fragment) || !ok) return false;
        entry.found = true;
    }
    return true;
}

bool add_stats(bson_t* out, Totals& t) {
    const double seconds = Timer::seconds(t.token_ticks);
    const double kib = static_cast<double>(t.input_bytes) / 1024.0;
    char hash[65], uc[16];
    if (!t.digest.hexdigest(hash)) return false;
    unicode_version(uc);
    BSON_APPEND_UTF8(out, "implementation", "C++");
    BSON_APPEND_UTF8(out, "rules_version", token_rules);
    BSON_APPEND_UTF8(out, "unicode_version", uc);
    BSON_APPEND_UTF8(out, "compiler", __VERSION__);
    BSON_APPEND_UTF8(out, "build_flags", MAI_BUILD_FLAGS);
    BSON_APPEND_UTF8(out, "driver", mongoc_get_version());
    BSON_APPEND_INT64(out, "documents", t.documents);
    BSON_APPEND_INT64(out, "input_bytes", t.input_bytes);
    BSON_APPEND_DOUBLE(out, "input_kib", kib);
    BSON_APPEND_INT64(out, "tokens", t.tokens);
    BSON_APPEND_INT64(out, "token_characters", t.token_characters);
    BSON_APPEND_DOUBLE(out, "average_token_length", t.tokens ? static_cast<double>(t.token_characters) / static_cast<double>(t.tokens) : 0.0);
    BSON_APPEND_DOUBLE(out, "tokenization_seconds", seconds);
    BSON_APPEND_DOUBLE(out, "kib_per_second", seconds ? kib / seconds : 0.0);
    BSON_APPEND_DOUBLE(out, "seconds_per_kib", kib ? seconds / kib : 0.0);
    BSON_APPEND_UTF8(out, "corpus_sha256", hash);
    bson_t sources;
    BSON_APPEND_DOCUMENT_BEGIN(out, "sources", &sources);
    for (auto* item = t.sources; item; item = item->next)
        BSON_APPEND_INT64(&sources, item->name, item->count);
    return bson_append_document_end(out, &sources);
}

bool parse_number(const wchar_t* input, int64_t& result) {
    if (!*input) return false;
    result = 0;
    for (; *input; ++input) {
        if (*input < L'0' || *input > L'9') return false;
        const auto digit = *input - L'0';
        if (result > (INT64_MAX - digit) / 10) return false;
        result = result * 10 + digit;
    }
    return true;
}

struct Options {
    const wchar_t* config = nullptr;
    const wchar_t* output = nullptr;
    const wchar_t* token_output = nullptr;
    ReadOptions read;
    int64_t progress = 0;
    bool examples = true;
    bool pretty = false;
};

int analyze(const Options& options) {
    const auto wall_start = Timer::now();
    char error[512], started[32], finished[32];
    utc_now(started);
    String config(options.config);
    if (!config.value) return failure("Invalid UTF-8 configuration path");
    Reader reader{open_documents(config.value, options.read, error)};
    if (!reader.value) return failure(error);
    Totals totals;
    if (!totals.digest.start()) return failure("Cannot initialize SHA-256");
    File token_output{nullptr};
    if (options.token_output) {
        String path(options.token_output);
        if (!path.value) return failure("Invalid output path");
        token_output.value = !strcmp(path.value, "-") ? stdout : fopen_utf8(path.value, L"wb");
        if (!token_output.value) return failure("Cannot open token output file");
    }

    Bson result, cases;
    Example examples[] = {{"6.4.5", "version"}, {"M2A_CPU", "connector"},
                          {"C++", "language"}, {"Gb/s", "unit"}};
    size_t remaining = sizeof(examples) / sizeof(*examples);
    TokenBuffer tokens;
    Document doc{};
    int rc;
    while ((rc = next_document(reader.value, doc, error)) > 0) {
        const auto start = Timer::now();
        const bool valid = tokens.tokenize(doc.text, doc.text_bytes);
        totals.token_ticks += Timer::now() - start;
        if (!valid) {
            fprintf(stderr, "Document %s: invalid UTF-8 or tokenizer limit\n", doc.id);
            return 1;
        }
        if (!totals.add(doc, tokens)) return failure("Cannot hash input");
        if (options.examples && remaining) {
            constexpr size_t count = sizeof(examples) / sizeof(*examples);
            if (!collect_cases(doc, examples, count, &cases.data)) return failure("Cannot record examples");
            remaining = 0;
            for (const auto& example : examples) if (!example.found) ++remaining;
        }
        if (token_output.value && !write_tokens(token_output.value, doc.id, tokens))
            return failure("Cannot write token output");
        tokens.clear();
        if (options.progress && totals.documents % options.progress == 0)
            fprintf(stderr, "Processed %lld documents\n", static_cast<long long>(totals.documents));
    }
    if (rc < 0) return failure(error);
    if (token_output.value && fflush(token_output.value) != 0) return failure("Cannot flush token output");

    bson_t read, projection, filter, sort;
    BSON_APPEND_DOCUMENT_BEGIN(&result.data, "read", &read);
    BSON_APPEND_UTF8(&read, "database", database_name(reader.value));
    BSON_APPEND_UTF8(&read, "collection", collection_name);
    BSON_APPEND_UTF8(&read, "config_path", config.value);
    BSON_APPEND_INT64(&read, "limit", options.read.limit);
    BSON_APPEND_INT32(&read, "batch_size", options.read.batch_size);
    BSON_APPEND_DOCUMENT_BEGIN(&read, "filter", &filter);
    BSON_APPEND_UTF8(&filter, "status", accepted_status);
    bson_append_document_end(&read, &filter);
    BSON_APPEND_DOCUMENT_BEGIN(&read, "projection", &projection);
    const char* fields[] = {"_id", "url", "source", "title", "text"};
    for (const auto* field : fields) BSON_APPEND_INT32(&projection, field, 1);
    bson_append_document_end(&read, &projection);
    BSON_APPEND_DOCUMENT_BEGIN(&read, "sort", &sort);
    BSON_APPEND_INT32(&sort, "_id", 1);
    bson_append_document_end(&read, &sort);
    bson_append_document_end(&result.data, &read);
    utc_now(finished);
    close_documents(reader.value);
    reader.value = nullptr;
    if (token_output.value && token_output.value != stdout) {
        FILE* current = token_output.value;
        token_output.value = nullptr;
        if (fclose(current) != 0) return failure("Cannot close token output");
    }
    const double wall_seconds = Timer::seconds(Timer::now() - wall_start);
    BSON_APPEND_UTF8(&result.data, "started_at", started);
    BSON_APPEND_UTF8(&result.data, "finished_at", finished);
    BSON_APPEND_DOUBLE(&result.data, "wall_seconds", wall_seconds);
    BSON_APPEND_BOOL(&result.data, "snapshot", false);
    BSON_APPEND_BOOL(&result.data, "examples_enabled", options.examples);
    BSON_APPEND_DOCUMENT(&result.data, "cases", &cases.data);
    if (!add_stats(&result.data, totals)) return failure("Cannot finalize statistics");

    if (options.output) {
        String path(options.output);
        if (!path.value || !write_summary(path.value, result.data, options.pretty)) return failure("Cannot save statistics");
    } else if (!write_summary(nullptr, result.data, options.pretty)) {
        return failure("Cannot write statistics");
    }
    return 0;
}

void help() {
    puts("tokenization --config FILE [--limit N] [--batch-size N] [--output FILE]\n"
         "             [--tokens-output FILE|-] [--no-examples] [--progress N] [--pretty]\n"
         "  limit 0 reads all accepted documents from MongoDB without writes.\n"
         "  --output saves indented UTF-8 JSON; --pretty indents the statistics on stdout.\n"
         "  --tokens-output - requires --output for statistics.\n"
         "tokenization --stdin   Test mode: JSONL {text: ...} -> {tokens: [...]}");
}
}

int wmain(int argc, wchar_t** argv) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    if (argc == 2 && !wcscmp(argv[1], L"--help")) { help(); return 0; }
    init_corpus();
    struct Runtime { ~Runtime() { cleanup_corpus(); } } runtime;
    try {
        if (argc == 2 && !wcscmp(argv[1], L"--stdin")) return process_stdin();
        Options options;
        for (int i = 1; i < argc; ++i) {
            const auto* arg = argv[i];
            if (!wcscmp(arg, L"--no-examples")) { options.examples = false; continue; }
            if (!wcscmp(arg, L"--pretty")) { options.pretty = true; continue; }
            if (i + 1 == argc) return failure("Missing argument; use --help");
            const auto* value = argv[++i];
            int64_t number = 0;
            if (!wcscmp(arg, L"--config")) options.config = value;
            else if (!wcscmp(arg, L"--output")) options.output = value;
            else if (!wcscmp(arg, L"--tokens-output")) options.token_output = value;
            else if (!wcscmp(arg, L"--limit") && parse_number(value, number)) options.read.limit = number;
            else if (!wcscmp(arg, L"--progress") && parse_number(value, number)) options.progress = number;
            else if (!wcscmp(arg, L"--batch-size") && parse_number(value, number) && number > 0 && number <= INT32_MAX)
                options.read.batch_size = static_cast<int32_t>(number);
            else return failure("Unknown option or invalid numeric value; use --help");
        }
        if (!options.config) return failure("--config is required outside test mode");
        if (options.token_output && !wcscmp(options.token_output, L"-") && !options.output)
            return failure("Use --output when tokens go to stdout");
        if (options.token_output && options.output && !wcscmp(options.token_output, options.output))
            return failure("Token output and statistics must have different paths");
        return analyze(options);
    } catch (...) {
        return failure("Unexpected error (for example, insufficient memory)");
    }
}
