#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string>

#include "codec.h"
#include "compressed_index.h"

namespace {

void usage() {
    std::cerr << "lab11-index-info --index INDEX.bin [--json]\n";
}

std::string json_escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (const char c : text) {
        if (c == '\\' || c == '"') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    std::string path;
    bool json = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--index" && i + 1 < argc) {
            path = argv[++i];
        } else if (argument == "--json") {
            json = true;
        } else if (argument == "--help") {
            usage();
            return 0;
        } else {
            usage();
            return 2;
        }
    }
    if (path.empty()) {
        usage();
        return 2;
    }

    lab11::CompressedIndex index;
    std::string error;
    if (!index.load(path, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    const lab11::CompressedIndex::SectionSizes sizes = index.sections();

    uint64_t doc_stream_bytes = 0;
    uint64_t tf_stream_bytes = 0;
    if (index.codec() == lab11::Codec::None) {
        doc_stream_bytes = index.total_postings() * 4ull;
        tf_stream_bytes = index.total_postings() * 4ull;
    } else {
        for (uint32_t id = 0; id < index.term_count(); ++id) {
            doc_stream_bytes += index.term_doc_bytes(id);
            tf_stream_bytes += index.term_tf_bytes(id);
        }
    }

    if (json) {
        std::cout << "{\n";
        std::cout << "  \"path\": \"" << json_escape(path) << "\",\n";
        std::cout << "  \"codec\": \"" << lab11::codec_name(index.codec()) << "\",\n";
        std::cout << "  \"stemming\": " << (index.has_stemming() ? "true" : "false") << ",\n";
        std::cout << "  \"documents\": " << index.doc_count() << ",\n";
        std::cout << "  \"terms\": " << index.term_count() << ",\n";
        std::cout << "  \"tokens\": " << index.total_tokens() << ",\n";
        std::cout << "  \"postings\": " << index.total_postings() << ",\n";
        std::cout << "  \"sections\": {\n";
        std::cout << "    \"header\": " << sizes.header << ",\n";
        std::cout << "    \"documents\": " << sizes.documents << ",\n";
        std::cout << "    \"dictionary\": " << sizes.dictionary << ",\n";
        std::cout << "    \"postings\": " << sizes.postings << ",\n";
        std::cout << "    \"total\": " << sizes.total << "\n";
        std::cout << "  },\n";
        std::cout << "  \"dictionary_detail\": {\n";
        std::cout << "    \"term_strings\": " << index.dictionary_strings_bytes() << ",\n";
        std::cout << "    \"posting_table\": " << index.dictionary_table_bytes() << ",\n";
        std::cout << "    \"block_size\": " << index.dictionary_block_size() << "\n";
        std::cout << "  },\n";
        std::cout << "  \"postings_detail\": {\n";
        std::cout << "    \"doc_delta_bytes\": " << doc_stream_bytes << ",\n";
        std::cout << "    \"tf_bytes\": " << tf_stream_bytes << ",\n";
        std::cout << "    \"positions_bytes\": 0\n";
        std::cout << "  }\n";
        std::cout << "}\n";
        return 0;
    }

    std::cout << "path: " << path << '\n';
    std::cout << "codec: " << lab11::codec_name(index.codec()) << '\n';
    std::cout << "stemming: " << (index.has_stemming() ? "yes" : "no") << '\n';
    std::cout << "documents: " << index.doc_count() << '\n';
    std::cout << "terms: " << index.term_count() << '\n';
    std::cout << "tokens: " << index.total_tokens() << '\n';
    std::cout << "postings: " << index.total_postings() << '\n';
    std::cout << "sections:\n";
    std::cout << "  header: " << sizes.header << '\n';
    std::cout << "  forward index: " << sizes.documents << '\n';
    std::cout << "  dictionary: " << sizes.dictionary << '\n';
    std::cout << "    term strings: " << index.dictionary_strings_bytes() << '\n';
    std::cout << "    posting table: " << index.dictionary_table_bytes() << '\n';
    std::cout << "    block size: " << index.dictionary_block_size() << '\n';
    std::cout << "  postings: " << sizes.postings << '\n';
    std::cout << "    doc deltas: " << doc_stream_bytes << '\n';
    std::cout << "    tf: " << tf_stream_bytes << '\n';
    std::cout << "  positions: 0\n";
    std::cout << "total: " << sizes.total << '\n';
    return 0;
}
