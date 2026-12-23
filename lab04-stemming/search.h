#pragma once
#include "stemmer.h"
#include "terms.h"
#include "corpus.h"
#include "tokenizer.h"

namespace lab {
inline constexpr size_t max_queries = 100, max_terms = 24;

struct Hit {
    char *id = nullptr, *title = nullptr, *url = nullptr, *source = nullptr;
    void capture(const Document& doc);
    ~Hit();
};

struct Matches {
    size_t count = 0, stored = 0;
    Hit* hits = nullptr;
    void append(const Document& doc, size_t top, size_t offset);
    ~Matches() { delete[] hits; }
};

struct Query {
    char *id = nullptr, *text = nullptr;
    uint32_t terms[2][max_terms] = {};
    size_t count[2] = {};
    Matches modes[2];
    ~Query() { free(id); free(text); }
};

double seconds();

class Search {
public:
    Search(size_t top, size_t offset, size_t cache_size);
    ~Search() { free(cache_); }
    Search(const Search&) = delete;
    Search& operator=(const Search&) = delete;

    void prepare_query(const char* id, const char* text);
    void scan_document(const Document& doc);
    void finish();
    void write_result(FILE* out, const char* database, int64_t limit, double wall, bool pretty) const;

    size_t queries = 0;
    Query prepared[max_queries];
    uint64_t documents = 0, input_bytes = 0, tokens = 0, changed = 0;
    size_t vocabulary[2] = {};
    double tokenization_seconds = 0, stemming_seconds = 0, matching_seconds = 0;
    char hash[65] = {};

private:
    struct Cache { uint32_t key, value; };
    struct Example { uint32_t surface, stem; };

    uint32_t normalized(uint32_t id, const Token& token);
    void add_example(uint32_t surface, uint32_t stem);

    uint32_t generation_ = 0;
    Terms terms_, sources_;
    uint32_t source_ids_[32] = {};
    size_t source_count_ = 0;
    const size_t top_, offset_, cache_size_;
    Cache* cache_ = nullptr;
    uint64_t cache_hits_ = 0, cache_misses_ = 0;
    Example examples_[40] = {};
    size_t example_count_ = 0;
    TokenBuffer buffer_;
    CorpusDigest digest_;
};
}
