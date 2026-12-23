#pragma once
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "compressed_index.h"
#include "query.h"

namespace lab13 {

// lnc.ltc: document weight 1 + log2(tf) (no idf), query weight
// (1 + log2(tf_q)) * log2(N / df), both vectors cosine-normalized.
inline double document_weight(uint32_t tf) {
    return tf ? 1.0 + std::log2(static_cast<double>(tf)) : 0.0;
}

inline double query_term_weight(uint32_t qtf, double idf, bool use_idf) {
    const double tf_weight = qtf ? 1.0 + std::log2(static_cast<double>(qtf)) : 0.0;
    return use_idf ? tf_weight * idf : tf_weight;
}

struct QueryWeight {
    uint32_t term_id = 0;
    uint32_t qtf = 0;
    double idf = 0.0;
    double weight = 0.0;
};

// Aggregates repeated query terms and resolves them against the dictionary.
void build_query_weights(const lab11::CompressedIndex& index,
                         const std::vector<QueryTerm>& terms, bool use_idf,
                         std::vector<QueryWeight>& out, double& norm);

}  // namespace lab13
