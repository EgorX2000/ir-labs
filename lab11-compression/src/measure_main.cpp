// Measures the compressed containers produced by this lab: section sizes,
// compression ratio, load time, and full decompression throughput. Query
// latency belongs to lab 13, which owns the ranked searcher.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "codec.h"
#include "compressed_index.h"
#include "index_v2.h"

namespace {

struct Stratum {
    uint64_t terms = 0;
    uint64_t postings = 0;
    uint64_t doc_bytes = 0;
    uint64_t tf_bytes = 0;
    uint64_t numbers = 0;
    double seconds = 0.0;
    double doc_bits = 0.0;
    double tf_bits = 0.0;
};

struct DecodeStats {
    double seconds = 0.0;
    uint64_t numbers = 0;
    uint64_t decoded_bytes = 0;
    uint64_t doc_bytes = 0;
    uint64_t tf_bytes = 0;
    Stratum all;
    Stratum rare;
    Stratum medium;
    Stratum frequent;
};

void usage() {
    std::cerr << "lab11-measure --baseline INDEX-v2.bin --index-dir results "
                 "--out results/measurements.json\n";
}

double seconds_since(const std::chrono::steady_clock::time_point& start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

std::string json_escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (const char c : text) {
        if (c == '\\' || c == '"') {
            out.push_back('\\');
            out.push_back(c);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

void add_stratum(Stratum& stratum, uint64_t postings, uint64_t doc_bytes, uint64_t tf_bytes,
                 double seconds, const std::vector<labv2::Posting>& values) {
    ++stratum.terms;
    stratum.postings += postings;
    stratum.doc_bytes += doc_bytes;
    stratum.tf_bytes += tf_bytes;
    stratum.numbers += postings * 2;
    stratum.seconds += seconds;
    uint32_t previous = 0;
    for (const labv2::Posting& posting : values) {
        const uint32_t delta = posting.doc - previous;
        previous = posting.doc;
        stratum.doc_bits += std::log2(static_cast<double>(delta) + 1.0);
        stratum.tf_bits += std::log2(static_cast<double>(posting.tf));
    }
}

Stratum* stratum_for(uint32_t df, DecodeStats& stats) {
    if (df < 10) return &stats.rare;
    if (df <= 1000) return &stats.medium;
    return &stats.frequent;
}

template <class Index>
DecodeStats decode_all(const Index& index) {
    DecodeStats stats;
    std::vector<labv2::Posting> postings;
    for (uint32_t term = 0; term < index.term_count(); ++term) {
        const uint32_t df = index.term_df(term);
        const uint64_t doc_bytes = index.term_doc_bytes(term);
        const uint64_t tf_bytes = index.term_tf_bytes(term);
        const auto started = std::chrono::steady_clock::now();
        index.postings(term, postings);
        const double elapsed = seconds_since(started);
        stats.seconds += elapsed;
        stats.numbers += postings.size() * 2;
        stats.decoded_bytes += doc_bytes + tf_bytes;
        stats.doc_bytes += doc_bytes;
        stats.tf_bytes += tf_bytes;
        Stratum& bucket = *stratum_for(df, stats);
        add_stratum(bucket, postings.size(), doc_bytes, tf_bytes, elapsed, postings);
        add_stratum(stats.all, postings.size(), doc_bytes, tf_bytes, elapsed, postings);
    }
    return stats;
}

void write_stratum(std::ostream& out, const Stratum& stratum) {
    out << "{\n";
    out << "        \"terms\": " << stratum.terms << ",\n";
    out << "        \"postings\": " << stratum.postings << ",\n";
    out << "        \"numbers\": " << stratum.numbers << ",\n";
    out << "        \"doc_bytes\": " << stratum.doc_bytes << ",\n";
    out << "        \"tf_bytes\": " << stratum.tf_bytes << ",\n";
    out << "        \"seconds\": " << stratum.seconds << ",\n";
    out << "        \"numbers_per_second\": "
        << (stratum.seconds > 0.0 ? stratum.numbers / stratum.seconds : 0.0) << ",\n";
    out << "        \"mb_per_second\": "
        << (stratum.seconds > 0.0
                ? (stratum.doc_bytes + stratum.tf_bytes) / stratum.seconds / 1e6
                : 0.0)
        << ",\n";
    out << "        \"theoretical_bits_per_number\": "
        << (stratum.numbers > 0
                ? (stratum.doc_bits + stratum.tf_bits) / stratum.numbers
                : 0.0)
        << "\n";
    out << "      }";
}

void write_decode(std::ostream& out, const DecodeStats& stats) {
    out << "      \"decompression\": {\n";
    out << "        \"numbers\": " << stats.numbers << ",\n";
    out << "        \"bytes\": " << stats.decoded_bytes << ",\n";
    out << "        \"seconds\": " << stats.seconds << ",\n";
    out << "        \"numbers_per_second\": "
        << (stats.seconds > 0.0 ? stats.numbers / stats.seconds : 0.0) << ",\n";
    out << "        \"mb_per_second\": "
        << (stats.seconds > 0.0 ? stats.decoded_bytes / stats.seconds / 1e6 : 0.0) << ",\n";
    out << "        \"all\": ";
    write_stratum(out, stats.all);
    out << ",\n        \"rare\": ";
    write_stratum(out, stats.rare);
    out << ",\n        \"medium\": ";
    write_stratum(out, stats.medium);
    out << ",\n        \"frequent\": ";
    write_stratum(out, stats.frequent);
    out << "\n      }";
}

}  // namespace

int main(int argc, char** argv) {
    std::string baseline_path;
    std::string index_dir = "results";
    std::string out_path = "results/measurements.json";
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--baseline" && i + 1 < argc) {
            baseline_path = argv[++i];
        } else if (argument == "--index-dir" && i + 1 < argc) {
            index_dir = argv[++i];
        } else if (argument == "--out" && i + 1 < argc) {
            out_path = argv[++i];
        } else if (argument == "--help") {
            usage();
            return 0;
        } else {
            usage();
            return 2;
        }
    }
    if (baseline_path.empty()) {
        usage();
        return 2;
    }

    std::string error;
    const auto raw_started = std::chrono::steady_clock::now();
    labv2::IndexV2 raw;
    if (!raw.load(baseline_path, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    const double raw_load_seconds = seconds_since(raw_started);
    const DecodeStats raw_decode = decode_all(raw);

    std::ofstream out(std::filesystem::u8path(out_path), std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "cannot write " << out_path << '\n';
        return 1;
    }
    out << std::setprecision(9);
    out << "{\n";
    out << "  \"baseline\": {\n";
    out << "    \"path\": \"" << json_escape(baseline_path) << "\",\n";
    out << "    \"bytes\": " << raw.file_bytes() << ",\n";
    out << "    \"documents\": " << raw.doc_count() << ",\n";
    out << "    \"terms\": " << raw.term_count() << ",\n";
    out << "    \"postings\": " << raw.total_postings() << ",\n";
    out << "    \"load_seconds\": " << raw_load_seconds << ",\n";
    write_decode(out, raw_decode);
    out << "\n  },\n";

    out << "  \"codecs\": {\n";
    bool first = true;
    for (const lab11::Codec codec :
         {lab11::Codec::Vb, lab11::Codec::Gamma, lab11::Codec::Simple9}) {
        const std::string name = lab11::codec_name(codec);
        const std::filesystem::path path =
            std::filesystem::u8path(index_dir) / ("index-v2-" + name + ".bin");
        const auto load_started = std::chrono::steady_clock::now();
        lab11::CompressedIndex compressed;
        if (!compressed.load(path.string(), error)) {
            std::cerr << error << '\n';
            return 1;
        }
        const double load_seconds = seconds_since(load_started);
        const DecodeStats decode = decode_all(compressed);
        const auto sizes = compressed.sections();
        const double ratio =
            static_cast<double>(raw.file_bytes()) / static_cast<double>(compressed.file_bytes());

        if (!first) out << ",\n";
        first = false;
        out << "    \"" << name << "\": {\n";
        out << "      \"path\": \"" << json_escape(path.string()) << "\",\n";
        out << "      \"bytes\": " << compressed.file_bytes() << ",\n";
        out << "      \"ratio\": " << ratio << ",\n";
        out << "      \"load_seconds\": " << load_seconds << ",\n";
        out << "      \"sections\": {\n";
        out << "        \"header\": " << sizes.header << ",\n";
        out << "        \"documents\": " << sizes.documents << ",\n";
        out << "        \"dictionary\": " << sizes.dictionary << ",\n";
        out << "        \"postings\": " << sizes.postings << ",\n";
        out << "        \"total\": " << sizes.total << "\n";
        out << "      },\n";
        write_decode(out, decode);
        out << "\n    }";
    }
    out << "\n  }\n";
    out << "}\n";

    std::cerr << "wrote " << out_path << '\n';
    return 0;
}
