// Verifies that every compressed container decodes back to the same documents,
// dictionary and postings as the uncompressed v2 index. Search is deliberately
// not part of this lab: the ranked searcher lives in lab 13 and reads the
// compressed containers produced here.
#include <algorithm>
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

struct CodecReport {
    std::string name;
    std::string path;
    bool loaded = false;
    bool documents_match = false;
    bool terms_match = false;
    uint64_t postings_compared = 0;
    uint64_t posting_mismatches = 0;
    uint64_t df_mismatches = 0;
    uint64_t missing_terms = 0;
    std::vector<std::string> failures;
};

void usage() {
    std::cerr << "lab11-verify --baseline INDEX-v2.bin --index-dir DIR "
                 "--out results/correctness.json\n";
}

std::string json_escape(const std::string& text) {
    std::ostringstream out;
    for (const unsigned char c : text) {
        switch (c) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (c < 0x20) {
                    out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                        << static_cast<int>(c) << std::dec;
                } else {
                    out << static_cast<char>(c);
                }
        }
    }
    return out.str();
}

void add_failure(CodecReport& report, const std::string& text) {
    if (report.failures.size() < 20) report.failures.push_back(text);
}

bool compare_documents(const labv2::IndexV2& raw, const lab11::CompressedIndex& compressed,
                       CodecReport& report) {
    (void)report;
    if (raw.doc_count() != compressed.doc_count()) return false;
    for (uint32_t doc = 0; doc < raw.doc_count(); ++doc) {
        const labv2::DocInfo& expected = raw.document(doc);
        const labv2::DocInfo& actual = compressed.document(doc);
        if (expected.id != actual.id || expected.title != actual.title ||
            expected.url != actual.url || expected.length != actual.length ||
            expected.norm != actual.norm) {
            return false;
        }
    }
    return true;
}

bool compare_postings(const labv2::IndexV2& raw, const lab11::CompressedIndex& compressed,
                      CodecReport& report) {
    std::vector<labv2::Posting> expected;
    std::vector<labv2::Posting> actual;
    for (uint32_t term = 0; term < raw.term_count(); ++term) {
        const std::string& text = raw.term_text(term);
        uint32_t other = 0;
        if (!compressed.find_term(text, other)) {
            ++report.missing_terms;
            add_failure(report, "missing term: " + text);
            continue;
        }
        if (raw.term_df(term) != compressed.term_df(other)) {
            ++report.df_mismatches;
            add_failure(report, "df mismatch: " + text);
        }
        raw.postings(term, expected);
        std::string error;
        if (!compressed.postings(other, actual, error)) {
            add_failure(report, "decode error: " + text + ": " + error);
            continue;
        }
        const size_t count = std::min(expected.size(), actual.size());
        report.postings_compared += count;
        if (expected.size() != actual.size()) {
            ++report.posting_mismatches;
            add_failure(report, "posting count mismatch: " + text);
            continue;
        }
        for (size_t i = 0; i < count; ++i) {
            if (expected[i].doc != actual[i].doc || expected[i].tf != actual[i].tf) {
                ++report.posting_mismatches;
                add_failure(report, "posting mismatch: " + text);
                break;
            }
        }
    }
    return report.missing_terms == 0 && report.df_mismatches == 0 &&
           report.posting_mismatches == 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string baseline_path;
    std::string index_dir = "results";
    std::string out_path = "results/correctness.json";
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

    labv2::IndexV2 raw;
    std::string error;
    if (!raw.load(baseline_path, error)) {
        std::cerr << error << '\n';
        return 1;
    }

    const std::filesystem::path directory = std::filesystem::u8path(index_dir);
    std::vector<CodecReport> reports;
    for (const lab11::Codec codec :
         {lab11::Codec::Vb, lab11::Codec::Gamma, lab11::Codec::Simple9}) {
        CodecReport report;
        report.name = lab11::codec_name(codec);
        const std::filesystem::path path =
            directory / ("index-v2-" + report.name + ".bin");
        report.path = path.string();
        std::cerr << "checking " << report.name << "...\n";

        lab11::CompressedIndex compressed;
        if (!compressed.load(report.path, error)) {
            add_failure(report, "load failed: " + error);
            reports.push_back(std::move(report));
            continue;
        }
        report.loaded = true;
        report.documents_match = compare_documents(raw, compressed, report);
        if (!report.documents_match) add_failure(report, "document metadata mismatch");
        report.terms_match = raw.term_count() == compressed.term_count();
        if (!report.terms_match) add_failure(report, "term count mismatch");
        if (!compare_postings(raw, compressed, report)) {
            std::cerr << "  mismatches: " << report.posting_mismatches << '\n';
        }
        reports.push_back(std::move(report));
    }

    bool all_ok = true;
    for (const CodecReport& report : reports) {
        if (!report.loaded || !report.documents_match || !report.terms_match ||
            report.posting_mismatches || report.df_mismatches || report.missing_terms) {
            all_ok = false;
        }
    }

    std::ofstream out(std::filesystem::u8path(out_path), std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "cannot write " << out_path << '\n';
        return 1;
    }
    out << "{\n";
    out << "  \"scope\": \"postings-only; ranking is verified in lab 13\",\n";
    out << "  \"baseline\": {\n";
    out << "    \"path\": \"" << json_escape(baseline_path) << "\",\n";
    out << "    \"bytes\": " << raw.file_bytes() << ",\n";
    out << "    \"documents\": " << raw.doc_count() << ",\n";
    out << "    \"terms\": " << raw.term_count() << ",\n";
    out << "    \"postings\": " << raw.total_postings() << "\n";
    out << "  },\n";
    out << "  \"all_postings_identical\": " << (all_ok ? "true" : "false") << ",\n";
    out << "  \"codecs\": {\n";
    for (size_t c = 0; c < reports.size(); ++c) {
        const CodecReport& report = reports[c];
        out << "    \"" << report.name << "\": {\n";
        out << "      \"path\": \"" << json_escape(report.path) << "\",\n";
        out << "      \"loaded\": " << (report.loaded ? "true" : "false") << ",\n";
        out << "      \"documents_match\": " << (report.documents_match ? "true" : "false")
            << ",\n";
        out << "      \"terms_match\": " << (report.terms_match ? "true" : "false") << ",\n";
        out << "      \"postings_compared\": " << report.postings_compared << ",\n";
        out << "      \"posting_mismatches\": " << report.posting_mismatches << ",\n";
        out << "      \"df_mismatches\": " << report.df_mismatches << ",\n";
        out << "      \"missing_terms\": " << report.missing_terms << ",\n";
        out << "      \"failures\": [";
        for (size_t i = 0; i < report.failures.size(); ++i) {
            if (i) out << ", ";
            out << "\"" << json_escape(report.failures[i]) << "\"";
        }
        out << "]\n";
        out << "    }" << (c + 1 == reports.size() ? "\n" : ",\n");
    }
    out << "  }\n";
    out << "}\n";

    if (!all_ok) {
        std::cerr << "compression verification failed\n";
        return 1;
    }
    std::cerr << "all postings verified\n";
    return 0;
}
