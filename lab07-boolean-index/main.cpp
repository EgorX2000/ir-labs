#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "corpus.h"
#include "index.h"
static void usage() {
    puts("indexer --config CONFIG --output INDEX [--limit N]");
}
int main(int argc, char** argv) {
    const char* config = nullptr;
    const char* output = nullptr;
    int64_t limit = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help")) {
            usage();
            return 0;
        }
        if (!strcmp(argv[i], "--config") && i + 1 < argc)
            config = argv[++i];
        else if (!strcmp(argv[i], "--output") && i + 1 < argc)
            output = argv[++i];
        else if (!strcmp(argv[i], "--limit") && i + 1 < argc)
            limit = _strtoi64(argv[++i], nullptr, 10);
        else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            return 2;
        }
    }
    if (!config || !output || limit < 0) {
        usage();
        return 2;
    }
    char error[512] = {};
    ReadOptions options;
    options.limit = limit;
    Index* index = index_create();
    init_corpus();
    const double start = GetTickCount64() / 1000.0;
    CorpusReader* reader = open_documents(config, options, error);
    if (!reader) {
        fprintf(stderr, "%s\n", error);
        cleanup_corpus();
        index_destroy(index);
        return 1;
    }
    Document document;
    int status;
    while ((status = next_document(reader, document, error)) > 0) {
        if (!index_add_document(index, document.title, document.url,
                                document.text, document.text_bytes, error)) {
            fprintf(stderr, "%s\n", error);
            close_documents(reader);
            cleanup_corpus();
            index_destroy(index);
            return 1;
        }
    }
    if (status < 0) {
        fprintf(stderr, "%s\n", error);
        close_documents(reader);
        cleanup_corpus();
        index_destroy(index);
        return 1;
    }
    close_documents(reader);
    if (!index_write(index, output, error)) {
        fprintf(stderr, "%s\n", error);
        cleanup_corpus();
        index_destroy(index);
        return 1;
    }
    const double elapsed = GetTickCount64() / 1000.0 - start;
    printf(
        "documents=%llu\nterms=%llu\ntokens=%llu\ninput_bytes=%llu\nseconds=%."
        "3f\n",
        (unsigned long long)index_documents(index),
        (unsigned long long)index_terms(index),
        (unsigned long long)index_tokens(index),
        (unsigned long long)index_bytes(index), elapsed);
    cleanup_corpus();
    index_destroy(index);
    return 0;
}

