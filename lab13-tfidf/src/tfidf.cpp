#include "tfidf.h"

#include <algorithm>
#include <utility>

namespace lab13 {

void build_query_weights(const lab11::CompressedIndex& index,
                         const std::vector<QueryTerm>& terms, bool use_idf,
                         std::vector<QueryWeight>& out, double& norm) {
    out.clear();
    norm = 0.0;
    if (terms.empty()) return;

    std::vector<QueryTerm> sorted = terms;
    std::sort(sorted.begin(), sorted.end(),
              [](const QueryTerm& a, const QueryTerm& b) { return a.term < b.term; });

    std::vector<std::pair<std::string, uint32_t>> groups;
    for (const QueryTerm& term : sorted) {
        if (!groups.empty() && groups.back().first == term.term) {
            groups.back().second += term.tf;
        } else {
            groups.push_back({term.term, term.tf});
        }
    }

    double sum_squares = 0.0;
    for (const auto& group : groups) {
        uint32_t term_id = 0;
        const bool found = index.find_term(group.first, term_id);
        QueryWeight weight;
        weight.term_id = found ? term_id : UINT32_MAX;
        weight.qtf = group.second;
        weight.idf = found ? index.idf(term_id) : 0.0;
        weight.weight = query_term_weight(group.second, weight.idf, use_idf);
        sum_squares += weight.weight * weight.weight;
        out.push_back(weight);
    }
    norm = std::sqrt(sum_squares);
}

}  // namespace lab13
