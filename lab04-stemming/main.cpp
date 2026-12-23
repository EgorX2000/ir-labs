#include "search.h"
#include "json_output.h"
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <limits.h>
#include <windows.h>

namespace {
struct Args {
    const char* config = "../../lab02-robot/configs/full.yaml";
    const char* query = nullptr;
    const wchar_t* output = nullptr;
    int64_t limit = 0;
    size_t top = 5, offset = 0, cache = 200000;
    bool forms = false, pretty = false;
};

struct Utf8Args {
    char** values;
    int count;
    explicit Utf8Args(int n) : values(new char*[static_cast<size_t>(n)]{}), count(n) {}
    ~Utf8Args() { for (int i = 0; i < count; ++i) free(values[i]); delete[] values; }
};

uint64_t number(const char* value, uint64_t maximum) {
    if (!*value) throw "expected decimal number";
    uint64_t out = 0;
    for (const char* p = value; *p; ++p) {
        if (*p < '0' || *p > '9') throw "expected decimal number";
        const auto digit = static_cast<uint64_t>(*p - '0');
        if (digit > maximum || out > (maximum - digit) / 10) throw "number out of range";
        out = out * 10 + digit;
    }
    return out;
}

Args parse(int argc, char** argv, wchar_t** wide_args) {
    Args args;
    for (int i = 1; i < argc; ++i) {
        const char* option = argv[i];
        if (!strcmp(option, "--forms")) { args.forms = true; continue; }
        if (!strcmp(option, "--pretty")) { args.pretty = true; continue; }
        if (i + 1 == argc) throw "missing option value";
        const char* value = argv[++i];
        if (!strcmp(option, "--config")) args.config = value;
        else if (!strcmp(option, "--query")) args.query = value;
        else if (!strcmp(option, "--output")) args.output = wide_args[i];
        else if (!strcmp(option, "--limit")) args.limit = static_cast<int64_t>(number(value, INT64_MAX));
        else if (!strcmp(option, "--top")) args.top = static_cast<size_t>(number(value, 50));
        else if (!strcmp(option, "--offset")) args.offset = static_cast<size_t>(number(value, 1000000000));
        else if (!strcmp(option, "--cache-size")) args.cache = static_cast<size_t>(number(value, 1000000));
        else throw "unknown option";
    }
    return args;
}

bool read_line(char (&line)[8192], bool first) {
    size_t length = 0;
    int c;
    while ((c = getchar()) != EOF && c != '\n') {
        if (c == 0 || length + 1 == sizeof(line)) throw "invalid or too long input line";
        line[length++] = static_cast<char>(c);
    }
    if (ferror(stdin)) throw "cannot read stdin";
    if (c == EOF && !length) return false;
    if (length && line[length - 1] == '\r') --length;
    line[length] = '\0';
    if (first && length >= 3 && !memcmp(line, "\xef\xbb\xbf", 3))
        memmove(line, line + 3, length - 2);
    return true;
}

struct Connection {
    CorpusReader* reader = nullptr;
    Connection() { init_corpus(); }
    ~Connection() { if (reader) close_documents(reader); cleanup_corpus(); }
};

class ResultFile {
public:
    explicit ResultFile(const wchar_t* path) : path_(path) {
        if (!path_) return;
        if (!*path_) throw "empty JSON output path";
        const size_t capacity = wcslen(path_) + 32;
        temporary_ = new wchar_t[capacity];
        if (swprintf(temporary_, capacity, L"%ls.tmp.%lu", path_, GetCurrentProcessId()) < 0) {
            delete[] temporary_;
            throw "cannot construct temporary JSON output path";
        }
        stream = _wfopen(temporary_, L"wb");
        if (!stream) {
            delete[] temporary_;
            throw "cannot open JSON output file (check its parent directory)";
        }
    }
    ResultFile(const ResultFile&) = delete;
    ResultFile& operator=(const ResultFile&) = delete;
    ~ResultFile() {
        if (!temporary_) return;
        if (stream) fclose(stream);
        DeleteFileW(temporary_);
        delete[] temporary_;
    }

    void finish() {
        if (!temporary_) {
            if (fflush(stdout) != 0) throw "cannot write stdout";
            return;
        }
        const int status = fclose(stream);
        stream = nullptr;
        if (status != 0 || !MoveFileExW(temporary_, path_, MOVEFILE_REPLACE_EXISTING))
            throw "cannot save JSON output file";
        delete[] temporary_;
        temporary_ = nullptr;
    }

    FILE* stream = stdout;

private:
    const wchar_t* path_;
    wchar_t* temporary_ = nullptr;
};

void fail_db(const char* error) {
    fprintf(stderr, "MongoDB: %s\n", error);
    throw "cannot read corpus";
}

void print_forms() {
    TokenBuffer buffer;
    char line[8192];
    bool first = true;
    while (read_line(line, first)) {
        first = false;
        if (!buffer.tokenize(line, strlen(line))) throw "invalid UTF-8 input";
        lab::JsonDocument forms;
        for (size_t i = 0; i < buffer.size(); ++i) {
            const auto token = buffer.at(i);
            if (token.bytes >= sizeof(line)) throw "token too long";
            const size_t stem_bytes = lab::stem_token(token.data, token.bytes);
            char key[24];
            snprintf(key, sizeof key, "%zu", i);
            lab::JsonDocument pair;
            lab::require_json(
                bson_append_utf8(&pair.value, "0", 1, token.data, static_cast<int>(token.bytes)) &&
                bson_append_utf8(&pair.value, "1", 1, token.data, static_cast<int>(stem_bytes)) &&
                BSON_APPEND_ARRAY(&forms.value, key, &pair.value));
        }
        if (!write_bson_json(stdout, forms.value, JsonFormat::array_line))
            throw "cannot write JSON output";
    }
}

void run_database(const Args& args, double start) {
    lab::Search search(args.top, args.offset, args.cache);
    if (args.query) search.prepare_query("q01", args.query);
    else {
        char line[8192];
        bool first = true;
        while (read_line(line, first)) {
            first = false;
            if (!*line || strspn(line, " \t") == strlen(line)) continue;
            char id[32];
            snprintf(id, sizeof(id), "q%02zu", search.queries + 1);
            search.prepare_query(id, line);
        }
    }
    if (!search.queries) throw "no query supplied (one UTF-8 query per line on stdin)";
    ResultFile output(args.output);
    Connection connection;
    char error[512] = {};
    connection.reader = open_documents(args.config, {args.limit, 32}, error);
    if (!connection.reader) fail_db(error);
    Document document{};
    int status;
    while ((status = next_document(connection.reader, document, error)) == 1) {
        search.scan_document(document);
        if (search.documents % 5000 == 0)
            fprintf(stderr, "Processed %llu documents\n", static_cast<unsigned long long>(search.documents));
    }
    if (status < 0) fail_db(error);
    search.finish();
    search.write_result(output.stream, database_name(connection.reader),
                        args.limit, lab::seconds() - start, args.pretty || args.output);
    output.finish();
}

}

int wmain(int argc, wchar_t** argv) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    try {
        if (argc == 2 && !wcscmp(argv[1], L"--help")) {
            puts("UTF-8 queries, one per stdin line. Default: stream accepted MongoDB documents.\n"
                 "  --config YAML --limit N --top 1..50 --offset N --cache-size N\n"
                 "  --query TEXT  one query via command line\n"
                 "  --output FILE  save indented UTF-8 JSON directly to a file\n"
                 "  --pretty       indent JSON on stdout\n"
                 "  --forms       test mode: emit token/stem pairs per stdin line without DB");
            return 0;
        }
        Utf8Args utf8(argc);
        for (int i = 0; i < argc; ++i) {
            utf8.values[i] = to_utf8(argv[i]);
            if (!utf8.values[i]) throw "cannot convert argument to UTF-8";
        }
        const Args args = parse(argc, utf8.values, argv);
        if (!args.top) throw "top must be positive";
        const double start = lab::seconds();
        if (args.forms) {
            if (args.output || args.pretty) throw "--forms emits one compact JSON array per line";
            print_forms();
            if (fflush(stdout) != 0) throw "cannot write stdout";
        } else {
            run_database(args, start);
        }
    } catch (const char* error) {
        fprintf(stderr, "Error: %s\n", error);
        return 1;
    } catch (...) {
        fputs("Error: allocation or internal failure\n", stderr);
        return 1;
    }
    return 0;
}
