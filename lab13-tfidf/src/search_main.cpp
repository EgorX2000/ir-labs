#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>

#include "ranked_search.h"

namespace {

void usage() {
    std::cerr << "lab13-search --index INDEX [--limit N] [--offset M] "
                 "[--scoring tfidf|tf|baseline] [--explain]\n";
}

std::string clean(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    }
    return out;
}

bool parse_scoring(const std::string& value, lab13::Scoring& scoring) {
    if (value == "tfidf") {
        scoring = lab13::Scoring::TfIdf;
        return true;
    }
    if (value == "tf") {
        scoring = lab13::Scoring::Tf;
        return true;
    }
    if (value == "baseline") {
        scoring = lab13::Scoring::Baseline;
        return true;
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    const char* path = nullptr;
    lab13::SearchOptions options;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--index" && i + 1 < argc) {
            path = argv[++i];
        } else if (argument == "--limit" && i + 1 < argc) {
            options.limit = static_cast<size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (argument == "--offset" && i + 1 < argc) {
            options.offset = static_cast<size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (argument == "--scoring" && i + 1 < argc) {
            if (!parse_scoring(argv[++i], options.scoring)) {
                std::cerr << "unknown scoring mode\n";
                return 2;
            }
        } else if (argument == "--explain") {
            options.explain = true;
        } else if (argument == "--help") {
            usage();
            return 0;
        } else {
            usage();
            return 2;
        }
    }
    if (!path) {
        usage();
        return 2;
    }

    lab11::CompressedIndex index;
    std::string error;
    if (!index.load(path, error)) {
        std::cerr << error << '\n';
        return 1;
    }

    std::cout << std::setprecision(12);
    std::string query;
    size_t query_number = 0;
    while (std::getline(std::cin, query)) {
        if (!query.empty() && query.back() == '\r') query.pop_back();
        ++query_number;
        std::cout << "QUERY\t" << query_number << '\t' << clean(query) << '\n';

        const auto started = std::chrono::steady_clock::now();
        error.clear();
        const lab13::SearchResult result = lab13::search(index, query, options, error);
        if (!error.empty()) {
            std::cout << "ERROR\t" << clean(error) << '\n';
            continue;
        }
        const double milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started)
                .count();

        std::cout << "COUNT\t" << result.candidate_count << '\n';
        std::cout << "MS\t" << milliseconds << '\n';
        for (size_t i = 0; i < result.hits.size(); ++i) {
            const lab13::RankedHit& hit = result.hits[i];
            const labv2::DocInfo& document = index.document(hit.doc);
            std::cout << "RANK\t" << (options.offset + i + 1) << "\tSCORE\t" << hit.score
                      << "\tDOCID\t" << hit.doc << "\tEXTID\t" << clean(document.id)
                      << "\tTITLE\t" << clean(document.title) << "\tURL\t" << clean(document.url)
                      << '\n';
            if (options.explain) {
                for (const lab13::Contribution& contribution : hit.contributions) {
                    std::cout << "EXPLAIN\t" << (options.offset + i + 1) << "\tTERM\t"
                              << clean(contribution.term) << "\tTF\t" << contribution.tf
                              << "\tIDF\t" << contribution.idf << "\tQW\t"
                              << contribution.query_weight << "\tDW\t"
                              << contribution.document_weight << "\tPROD\t"
                              << contribution.product << '\n';
                }
            }
        }
    }
    return 0;
}
