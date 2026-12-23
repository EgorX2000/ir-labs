#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "corpus.h"
#include "index_v2.h"

namespace {

void usage() {
    std::puts("lab11-build --config CONFIG --output INDEX [--limit N] [--meta FILE]");
}

std::string json_escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (const char c : text) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c);
        }
    }
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    const char* config = nullptr;
    const char* output = nullptr;
    const char* meta = nullptr;
    long long limit = 0;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--help")) {
            usage();
            return 0;
        }
        if (!std::strcmp(argv[i], "--config") && i + 1 < argc) {
            config = argv[++i];
        } else if (!std::strcmp(argv[i], "--output") && i + 1 < argc) {
            output = argv[++i];
        } else if (!std::strcmp(argv[i], "--meta") && i + 1 < argc) {
            meta = argv[++i];
        } else if (!std::strcmp(argv[i], "--limit") && i + 1 < argc) {
            limit = std::strtoll(argv[++i], nullptr, 10);
        } else {
            std::fprintf(stderr, "unknown argument: %s\n", argv[i]);
            return 2;
        }
    }
    if (!config || !output || limit < 0) {
        usage();
        return 2;
    }

    const auto started = std::chrono::steady_clock::now();
    char error[512] = {};
    init_corpus();
    ReadOptions options;
    options.limit = limit;
    CorpusReader* reader = open_documents(config, options, error);
    if (!reader) {
        std::fprintf(stderr, "%s\n", error);
        cleanup_corpus();
        return 1;
    }

    CorpusDigest digest;
    if (!digest.start()) {
        std::fprintf(stderr, "cannot initialize snapshot digest\n");
        close_documents(reader);
        cleanup_corpus();
        return 1;
    }

    std::vector<labv2::DocumentInput> documents;
    Document row;
    int status = 0;
    while ((status = next_document(reader, row, error)) > 0) {
        labv2::DocumentInput input;
        input.id = row.id;
        input.title = row.title;
        input.url = row.url;
        input.text.assign(row.text, row.text_bytes);
        if (!digest.update(row.id, row.text, row.text_bytes)) {
            std::fprintf(stderr, "cannot update snapshot digest\n");
            close_documents(reader);
            cleanup_corpus();
            return 1;
        }
        documents.push_back(std::move(input));
    }
    if (status < 0) {
        std::fprintf(stderr, "%s\n", error);
        close_documents(reader);
        cleanup_corpus();
        return 1;
    }
    close_documents(reader);

    char snapshot_sha256[65] = {};
    if (!digest.hexdigest(snapshot_sha256)) {
        std::fprintf(stderr, "cannot finalize snapshot digest\n");
        cleanup_corpus();
        return 1;
    }

    labv2::IndexStats stats;
    std::string build_error;
    if (!labv2::build_index(documents, output, 0, stats, build_error)) {
        std::fprintf(stderr, "%s\n", build_error.c_str());
        cleanup_corpus();
        return 1;
    }

    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("documents=%u\nterms=%u\ntokens=%llu\npostings=%llu\ninput_bytes=%llu\n"
                "index_bytes=%llu\navg_doc_length=%.6f\nstemming=0\nseconds=%.3f\n"
                "snapshot_sha256=%s\n",
                stats.documents, stats.terms, static_cast<unsigned long long>(stats.tokens),
                static_cast<unsigned long long>(stats.postings),
                static_cast<unsigned long long>(stats.input_bytes),
                static_cast<unsigned long long>(stats.file_bytes), stats.average_document_length,
                seconds, snapshot_sha256);

    if (meta) {
        std::ofstream out(meta, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::fprintf(stderr, "cannot write meta file\n");
            cleanup_corpus();
            return 1;
        }
        out << "{\n"
            << "  \"index\": \"" << json_escape(output) << "\",\n"
            << "  \"config\": \"" << json_escape(config) << "\",\n"
            << "  \"filter\": {\"status\": \"accepted\"},\n"
            << "  \"sort\": {\"_id\": 1},\n"
            << "  \"documents\": " << stats.documents << ",\n"
            << "  \"terms\": " << stats.terms << ",\n"
            << "  \"tokens\": " << stats.tokens << ",\n"
            << "  \"postings\": " << stats.postings << ",\n"
            << "  \"input_bytes\": " << stats.input_bytes << ",\n"
            << "  \"index_bytes\": " << stats.file_bytes << ",\n"
            << "  \"average_document_length\": " << stats.average_document_length << ",\n"
            << "  \"stemming\": false,\n"
            << "  \"seconds\": " << seconds << ",\n"
            << "  \"snapshot_sha256\": \"" << snapshot_sha256 << "\"\n"
            << "}\n";
        if (!out) {
            std::fprintf(stderr, "cannot write meta file\n");
            cleanup_corpus();
            return 1;
        }
    }

    cleanup_corpus();
    return 0;
}
