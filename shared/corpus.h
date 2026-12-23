#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct ReadOptions { int64_t limit = 0; int32_t batch_size = 32; };
struct Document {
    const char* id;
    const char* url;
    const char* source;
    const char* title;
    const char* text;
    size_t text_bytes;
};

struct CorpusReader;
inline constexpr char collection_name[] = "documents";
inline constexpr char accepted_status[] = "accepted";

// The config is UTF-8 YAML. A reader owns its client, collection and cursor
// and must be closed. Call init_corpus/cleanup_corpus once per process.
void init_corpus();
void cleanup_corpus();
CorpusReader* open_documents(const char* config, ReadOptions options, char (&error)[512]);
const char* database_name(const CorpusReader* reader);
// Row pointers are borrowed until the next next_document call or close.
// Returns 1 for a document, 0 on EOF and -1 on error.
int next_document(CorpusReader* reader, Document& out, char (&error)[512]);
void close_documents(CorpusReader* reader);

// Same stream framing as Python: u64 BE length followed by each UTF-8 field.
class CorpusDigest {
public:
    CorpusDigest() = default;
    CorpusDigest(const CorpusDigest&) = delete;
    CorpusDigest& operator=(const CorpusDigest&) = delete;
    ~CorpusDigest();
    bool start();
    bool update(const char* id, const char* text, size_t bytes);
    bool hexdigest(char (&out)[65]); // finalizes; single use
private:
    void* provider_ = nullptr;
    void* hash_ = nullptr;
    unsigned char* storage_ = nullptr;
    bool add_field(const char* data, size_t bytes);
};

// UTF-8 conversion for Windows arguments and filenames. Result of to_utf8
// is allocated by malloc and belongs to the caller.
char* to_utf8(const wchar_t* wide);
FILE* fopen_utf8(const char* path, const wchar_t* mode);
