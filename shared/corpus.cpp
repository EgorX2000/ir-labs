#include "corpus.h"

#include <mongoc/mongoc.h>
#include <windows.h>
#include <bcrypt.h>
#include <yaml.h>
#include <stdlib.h>
#include <string.h>

char* to_utf8(const wchar_t* wide) {
    int len = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, nullptr, 0, nullptr, nullptr);
    if (!len) return nullptr;
    auto* out = static_cast<char*>(malloc(len));
    if (!out) return nullptr;
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, out, len, nullptr, nullptr)) {
        free(out);
        return nullptr;
    }
    return out;
}

FILE* fopen_utf8(const char* path, const wchar_t* mode) {
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
    if (!len) return nullptr;
    auto* wide = static_cast<wchar_t*>(malloc(sizeof(wchar_t) * static_cast<size_t>(len)));
    if (!wide) return nullptr;
    const int converted = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, len);
    FILE* file = converted ? _wfopen(wide, mode) : nullptr;
    free(wide);
    return file;
}

namespace {

struct DatabaseConfig {
    char* uri = nullptr;
    char* name = nullptr;
    ~DatabaseConfig() { bson_free(uri); bson_free(name); }
};

yaml_node_t* field(yaml_document_t& doc, yaml_node_t* mapping, const char* key) {
    if (!mapping || mapping->type != YAML_MAPPING_NODE) return nullptr;
    for (auto* pair = mapping->data.mapping.pairs.start; pair != mapping->data.mapping.pairs.top; ++pair) {
        const auto* node = yaml_document_get_node(&doc, pair->key);
        if (node && node->type == YAML_SCALAR_NODE &&
            node->data.scalar.length == strlen(key) &&
            memcmp(node->data.scalar.value, key, node->data.scalar.length) == 0)
            return yaml_document_get_node(&doc, pair->value);
    }
    return nullptr;
}

char* config_string(const yaml_node_t* node) {
    if (!node || node->type != YAML_SCALAR_NODE || !node->data.scalar.length) return nullptr;
    const auto* value = reinterpret_cast<const char*>(node->data.scalar.value);
    if (strlen(value) != node->data.scalar.length || strspn(value, " \r\n\t") == node->data.scalar.length)
        return nullptr;
    return bson_strdup(value);
}

bool load_config(const char* path, DatabaseConfig& config, char (&error)[512]) {
    FILE* input = fopen_utf8(path, L"rb");
    if (!input) {
        snprintf(error, sizeof(error), "Cannot open YAML configuration");
        return false;
    }

    yaml_parser_t parser;
    const bool initialized = yaml_parser_initialize(&parser);
    bool ok = false;
    if (initialized) {
        yaml_document_t doc;
        yaml_parser_set_input_file(&parser, input);
        if (yaml_parser_load(&parser, &doc)) {
            auto* db = field(doc, yaml_document_get_root_node(&doc), "db");
            config.uri = config_string(field(doc, db, "uri"));
            config.name = config_string(field(doc, db, "name"));
            ok = config.uri && config.name;
            if (!ok) snprintf(error, sizeof(error), "YAML must provide non-empty db.uri and db.name");
            yaml_document_delete(&doc);
        } else {
            snprintf(error, sizeof(error), "Invalid YAML near line %zu", parser.problem_mark.line + 1);
        }
        yaml_parser_delete(&parser);
    } else {
        snprintf(error, sizeof(error), "Cannot initialize YAML parser");
    }
    fclose(input);
    return ok;
}

const char* utf8_field(const bson_t* doc, const char* name, uint32_t* bytes = nullptr) {
    bson_iter_t it;
    if (!bson_iter_init_find(&it, doc, name) || !BSON_ITER_HOLDS_UTF8(&it)) return nullptr;
    return bson_iter_utf8(&it, bytes);
}
}

struct CorpusReader {
    mongoc_client_t* client;
    mongoc_collection_t* collection;
    mongoc_cursor_t* cursor;
    char* db_name;
    char id_buffer[25];
};

void init_corpus() { mongoc_init(); }
void cleanup_corpus() { mongoc_cleanup(); }

CorpusReader* open_documents(const char* path, ReadOptions options, char (&error)[512]) {
    if (!path || options.limit < 0 || options.batch_size < 1) {
        snprintf(error, sizeof(error), "Invalid configuration path or read options");
        return nullptr;
    }
    DatabaseConfig config;
    if (!load_config(path, config, error)) return nullptr;

    bson_error_t driver_error;
    mongoc_uri_t* uri = mongoc_uri_new_with_error(config.uri, &driver_error);
    if (!uri) {
        snprintf(error, sizeof(error), "Invalid MongoDB URI in db.uri");
        return nullptr;
    }
    mongoc_uri_set_option_as_int32(uri, MONGOC_URI_SERVERSELECTIONTIMEOUTMS, 5000);
    mongoc_uri_set_option_as_int32(uri, MONGOC_URI_CONNECTTIMEOUTMS, 5000);
    mongoc_uri_set_option_as_int32(uri, MONGOC_URI_SOCKETTIMEOUTMS, 60000);
    mongoc_client_t* client = mongoc_client_new_from_uri_with_error(uri, &driver_error);
    mongoc_uri_destroy(uri);
    if (!client) {
        snprintf(error, sizeof(error), "Cannot initialize MongoDB client");
        return nullptr;
    }
    mongoc_client_set_appname(client, "MAI-IR-C++-readonly");

    auto* reader = static_cast<CorpusReader*>(bson_malloc0(sizeof(CorpusReader)));
    reader->client = client;
    reader->db_name = bson_strdup(config.name);
    reader->collection = mongoc_client_get_collection(client, config.name, collection_name);

    bson_t filter = BSON_INITIALIZER, opts = BSON_INITIALIZER, projection, sort;
    BSON_APPEND_UTF8(&filter, "status", accepted_status);
    BSON_APPEND_DOCUMENT_BEGIN(&opts, "projection", &projection);
    const char* const fields[] = {"_id", "url", "source", "title", "text"};
    for (const char* key : fields)
        BSON_APPEND_INT32(&projection, key, 1);
    bson_append_document_end(&opts, &projection);
    BSON_APPEND_DOCUMENT_BEGIN(&opts, "sort", &sort);
    BSON_APPEND_INT32(&sort, "_id", 1);
    bson_append_document_end(&opts, &sort);
    BSON_APPEND_INT32(&opts, "batchSize", options.batch_size);
    if (options.limit) BSON_APPEND_INT64(&opts, "limit", options.limit);
    reader->cursor = mongoc_collection_find_with_opts(reader->collection, &filter, &opts, nullptr);
    bson_destroy(&opts);
    bson_destroy(&filter);
    return reader;
}

const char* database_name(const CorpusReader* reader) { return reader->db_name; }

int next_document(CorpusReader* reader, Document& out, char (&error)[512]) {
    const bson_t* row;
    if (!mongoc_cursor_next(reader->cursor, &row)) {
        bson_error_t failure;
        if (mongoc_cursor_error(reader->cursor, &failure)) {
            snprintf(error, sizeof(error), "MongoDB read failed: %.470s", failure.message);
            return -1;
        }
        return 0;
    }

    bson_iter_t it;
    if (bson_iter_init_find(&it, row, "_id") && BSON_ITER_HOLDS_OID(&it)) {
        bson_oid_to_string(bson_iter_oid(&it), reader->id_buffer);
        out.id = reader->id_buffer;
    } else {
        out.id = utf8_field(row, "_id");
    }
    if (!out.id) {
        snprintf(error, sizeof(error), "_id must be an ObjectId or a UTF-8 string");
        return -1;
    }
    uint32_t bytes = 0;
    out.text = utf8_field(row, "text", &bytes);
    if (!out.text) {
        snprintf(error, sizeof(error), "Document %.200s has a missing or non-string text", out.id);
        return -1;
    }
    out.text_bytes = bytes;
    out.url = utf8_field(row, "url");
    out.source = utf8_field(row, "source");
    out.title = utf8_field(row, "title");
    if (!out.url) out.url = "";
    if (!out.source) out.source = "unknown";
    if (!out.title) out.title = "";
    return 1;
}

void close_documents(CorpusReader* reader) {
    if (!reader) return;
    mongoc_cursor_destroy(reader->cursor);
    mongoc_collection_destroy(reader->collection);
    mongoc_client_destroy(reader->client);
    bson_free(reader->db_name);
    bson_free(reader);
}

CorpusDigest::~CorpusDigest() {
    if (hash_) BCryptDestroyHash(hash_);
    if (provider_) BCryptCloseAlgorithmProvider(provider_, 0);
    free(storage_);
}

bool CorpusDigest::start() {
    DWORD size = 0, written = 0;
    if (provider_ || BCryptOpenAlgorithmProvider(&provider_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
        BCryptGetProperty(provider_, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&size),
                          sizeof(size), &written, 0) < 0) return false;
    storage_ = static_cast<unsigned char*>(malloc(size));
    return storage_ && BCryptCreateHash(provider_, &hash_, storage_, size, nullptr, 0, 0) >= 0;
}

bool CorpusDigest::add_field(const char* data, size_t size) {
    uint64_t n = size;
    unsigned char prefix[8];
    for (int i = 7; i >= 0; --i, n >>= 8) prefix[i] = static_cast<unsigned char>(n);
    if (!hash_ || BCryptHashData(hash_, prefix, sizeof(prefix), 0) < 0) return false;
    while (size) {
        const ULONG len = size > 0x40000000 ? 0x40000000 : static_cast<ULONG>(size);
        if (BCryptHashData(hash_, reinterpret_cast<PUCHAR>(const_cast<char*>(data)), len, 0) < 0)
            return false;
        data += len;
        size -= len;
    }
    return true;
}

bool CorpusDigest::update(const char* id, const char* text, size_t bytes) {
    return add_field(id, strlen(id)) && add_field(text, bytes);
}

bool CorpusDigest::hexdigest(char (&out)[65]) {
    unsigned char buffer[32];
    if (!hash_ || BCryptFinishHash(hash_, buffer, sizeof(buffer), 0) < 0) return false;
    constexpr char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(buffer); ++i) {
        out[2 * i] = digits[buffer[i] >> 4];
        out[2 * i + 1] = digits[buffer[i] & 15];
    }
    out[64] = '\0';
    return true;
}
