#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "compressed_index.h"
#include "query.h"

namespace lab13 {

enum class Scoring { TfIdf, Tf, Baseline };

struct SearchOptions {
    size_t limit = 10;
    size_t offset = 0;
    Scoring scoring = Scoring::TfIdf;
    bool explain = false;
};

struct Contribution {
    std::string term;
    uint32_t tf = 0;
    double idf = 0.0;
    double query_weight = 0.0;
    double document_weight = 0.0;
    double product = 0.0;
};

struct RankedHit {
    uint32_t doc = 0;
    double score = 0.0;
    std::vector<Contribution> contributions;
};

struct ScoredDoc {
    uint32_t doc = 0;
    double score = 0.0;
};

struct SearchResult {
    std::vector<RankedHit> hits;
    size_t candidate_count = 0;
    QueryMode mode = QueryMode::Free;
};

// Strict set for Boolean mode; intersection of posting lists for Free mode
// (a space means AND, like lab 8).
bool collect_candidates(const lab11::CompressedIndex& index, const ParsedQuery& query,
                        std::vector<uint32_t>& candidates, std::string& error);

// Fills scores for every document id; candidates with no term keep 0.
bool score_candidates(const lab11::CompressedIndex& index, const ParsedQuery& query,
                      const std::vector<uint32_t>& candidates, Scoring scoring,
                      std::vector<double>& scores, std::string& error);

// Deterministic order: score desc, then doc id asc.
std::vector<ScoredDoc> select_top_k(const std::vector<uint32_t>& candidates,
                                    const std::vector<double>& scores, size_t k);
std::vector<ScoredDoc> sort_all(const std::vector<uint32_t>& candidates,
                                const std::vector<double>& scores);

// The searcher consumes the containers built by lab 11: vb, gamma, simple9 and
// the byte-identical `none` variant of the v2 index. It never builds an index.
SearchResult search(const lab11::CompressedIndex& index, const std::string& query,
                    const SearchOptions& options, std::string& error);

}  // namespace lab13
