#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string>

#include "codec.h"
#include "index_compress.h"
#include "index_v2.h"

namespace {

void usage() {
    std::cerr << "lab11-compress --input RAW-INDEX-v2.bin --output OUT.bin "
                 "--codec none|vb|gamma|simple9\n";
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
    std::string input;
    std::string output;
    std::string codec_text;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if ((argument == "--input" || argument == "--index") && i + 1 < argc) {
            input = argv[++i];
        } else if (argument == "--output" && i + 1 < argc) {
            output = argv[++i];
        } else if (argument == "--codec" && i + 1 < argc) {
            codec_text = argv[++i];
        } else if (argument == "--help") {
            usage();
            return 0;
        } else {
            usage();
            return 2;
        }
    }
    if (input.empty() || output.empty() || codec_text.empty()) {
        usage();
        return 2;
    }
    lab11::Codec codec;
    if (!lab11::parse_codec(codec_text, codec)) {
        std::cerr << "unknown codec: " << codec_text << '\n';
        return 2;
    }

    const auto load_start = std::chrono::steady_clock::now();
    labv2::IndexV2 index;
    std::string error;
    if (!index.load(input, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    const double load_seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - load_start).count();

    lab11::CompressStats stats;
    if (!lab11::compress_index(input, index, codec, output, stats, error)) {
        std::cerr << error << '\n';
        return 1;
    }

    std::cout << std::setprecision(6);
    std::cout << "{\n";
    std::cout << "  \"input\": \"" << json_escape(input) << "\",\n";
    std::cout << "  \"output\": \"" << json_escape(output) << "\",\n";
    std::cout << "  \"codec\": \"" << lab11::codec_name(codec) << "\",\n";
    std::cout << "  \"load_seconds\": " << load_seconds << ",\n";
    std::cout << "  \"encode_seconds\": " << stats.encode_seconds << ",\n";
    std::cout << "  \"dictionary_seconds\": " << stats.dictionary_seconds << ",\n";
    std::cout << "  \"write_seconds\": " << stats.write_seconds << ",\n";
    std::cout << "  \"documents\": " << stats.documents << ",\n";
    std::cout << "  \"terms\": " << stats.terms << ",\n";
    std::cout << "  \"postings\": " << stats.postings << ",\n";
    std::cout << "  \"block_size\": " << stats.block_size << ",\n";
    std::cout << "  \"documents_bytes\": " << stats.documents_bytes << ",\n";
    std::cout << "  \"term_strings_bytes\": " << stats.term_strings_bytes << ",\n";
    std::cout << "  \"table_bytes\": " << stats.table_bytes << ",\n";
    std::cout << "  \"dictionary_bytes\": " << stats.dictionary_bytes << ",\n";
    std::cout << "  \"postings_bytes\": " << stats.postings_bytes << ",\n";
    std::cout << "  \"total_bytes\": " << stats.total_bytes << "\n";
    std::cout << "}\n";
    return 0;
}
