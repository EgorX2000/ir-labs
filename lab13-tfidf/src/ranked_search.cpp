#include "ranked_search.h"

#include <algorithm>
#include <exception>
#include <limits>
#include <unordered_map>
#include <utility>

#include "tfidf.h"

namespace lab13 {
namespace {

bool better(const ScoredDoc& a, const ScoredDoc& b) {
    if (a.score != b.score) return a.score > b.score;
    return a.doc < b.doc;
}

bool worse(const ScoredDoc& a, const ScoredDoc& b) { return better(b, a); }

void sift_up(std::vector<ScoredDoc>& heap, size_t index) {
    while (index > 0) {
        const size_t parent = (index - 1) / 2;
        if (!worse(heap[index], heap[parent])) break;
        std::swap(heap[index], heap[parent]);
        index = parent;
    }
}

void sift_down(std::vector<ScoredDoc>& heap, size_t index) {
    for (;;) {
        const size_t left = index * 2 + 1;
        if (left >= heap.size()) break;
        size_t child = left;
        const size_t right = left + 1;
        if (right < heap.size() && worse(heap[right], heap[left])) child = right;
        if (!worse(heap[child], heap[index])) break;
        std::swap(heap[index], heap[child]);
        index = child;
    }
}

std::vector<uint32_t> intersect_sorted(const std::vector<uint32_t>& a,
                                       const std::vector<uint32_t>& b) {
    std::vector<uint32_t> result;
    result.reserve(std::min(a.size(), b.size()));
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) {
            result.push_back(a[i]);
            ++i;
            ++j;
        } else if (a[i] < b[j]) {
            ++i;
        } else {
            ++j;
        }
    }
    return result;
}

std::vector<uint32_t> union_sorted(const std::vector<uint32_t>& a,
                                   const std::vector<uint32_t>& b) {
    std::vector<uint32_t> result;
    result.reserve(a.size() + b.size());
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        if (j == b.size() || (i < a.size() && a[i] < b[j])) {
            result.push_back(a[i++]);
        } else if (i == a.size() || b[j] < a[i]) {
            result.push_back(b[j++]);
        } else {
            result.push_back(a[i++]);
            ++j;
        }
    }
    return result;
}

std::vector<uint32_t> complement_sorted(const std::vector<uint32_t>& a, uint32_t doc_count) {
    std::vector<uint32_t> result;
    result.reserve(doc_count - std::min<uint32_t>(doc_count, static_cast<uint32_t>(a.size())));
    size_t j = 0;
    for (uint32_t doc = 0; doc < doc_count; ++doc) {
        if (j < a.size() && a[j] == doc) {
            ++j;
        } else {
            result.push_back(doc);
        }
    }
    return result;
}

bool evaluate(const lab11::CompressedIndex& index, const QueryNode& node,
              std::unordered_map<std::string, std::vector<uint32_t>>& cache,
              std::vector<uint32_t>& out) {
    switch (node.kind) {
        case QueryNode::Kind::Term: {
            auto it = cache.find(node.term);
            if (it != cache.end()) {
                out = it->second;
                return true;
            }
            uint32_t term_id = 0;
            std::vector<uint32_t> docs;
            if (index.find_term(node.term, term_id)) {
                std::vector<labv2::Posting> postings;
                index.postings(term_id, postings);
                docs.reserve(postings.size());
                for (const labv2::Posting& posting : postings) docs.push_back(posting.doc);
            }
            it = cache.emplace(node.term, std::move(docs)).first;
            out = it->second;
            return true;
        }
        case QueryNode::Kind::Not: {
            if (!node.left) return false;
            std::vector<uint32_t> inner;
            if (!evaluate(index, *node.left, cache, inner)) return false;
            out = complement_sorted(inner, index.doc_count());
            return true;
        }
        case QueryNode::Kind::And:
        case QueryNode::Kind::Or: {
            if (!node.left || !node.right) return false;
            std::vector<uint32_t> left, right;
            if (!evaluate(index, *node.left, cache, left)) return false;
            if (!evaluate(index, *node.right, cache, right)) return false;
            out = node.kind == QueryNode::Kind::And ? intersect_sorted(left, right)
                                                    : union_sorted(left, right);
            return true;
        }
    }
    return false;
}

}  // namespace

bool collect_candidates(const lab11::CompressedIndex& index, const ParsedQuery& query,
                        std::vector<uint32_t>& candidates, std::string& error) {
    candidates.clear();
    error.clear();
    if (query.mode == QueryMode::Boolean) {
        if (!query.root) {
            error = "missing boolean expression";
            return false;
        }
        std::unordered_map<std::string, std::vector<uint32_t>> cache;
        if (!evaluate(index, *query.root, cache, candidates)) {
            error = "cannot evaluate boolean query";
            return false;
        }
        return true;
    }

    // Free mode follows lab 8: terms separated by spaces are combined with
    // AND. Boolean operators still select the strict candidate set through the
    // AST path above.
    std::vector<std::string> seen;
    seen.reserve(query.terms.size());
    bool first = true;
    for (const QueryTerm& term : query.terms) {
        if (std::find(seen.begin(), seen.end(), term.term) != seen.end()) continue;
        seen.push_back(term.term);
        uint32_t term_id = 0;
        if (!index.find_term(term.term, term_id)) {
            candidates.clear();
            return true;
        }
        std::vector<labv2::Posting> postings;
        index.postings(term_id, postings);
        std::vector<uint32_t> docs;
        docs.reserve(postings.size());
        for (const labv2::Posting& posting : postings) docs.push_back(posting.doc);
        if (first) {
            candidates = std::move(docs);
            first = false;
        } else {
            candidates = intersect_sorted(candidates, docs);
        }
        if (candidates.empty()) break;
    }
    return true;
}

bool score_candidates(const lab11::CompressedIndex& index, const ParsedQuery& query,
                      const std::vector<uint32_t>& candidates, Scoring scoring,
                      std::vector<double>& scores, std::string& error) {
    error.clear();
    const uint32_t n = index.doc_count();
    scores.assign(n, 0.0);
    if (scoring == Scoring::Baseline) return true;

    std::vector<QueryWeight> weights;
    double query_norm = 0.0;
    build_query_weights(index, query.terms, scoring == Scoring::TfIdf, weights, query_norm);

    for (const QueryWeight& weight : weights) {
        if (weight.term_id == UINT32_MAX || weight.weight == 0.0) continue;
        std::vector<labv2::Posting> postings;
        index.postings(weight.term_id, postings);
        for (const labv2::Posting& posting : postings) {
            scores[posting.doc] += weight.weight * document_weight(posting.tf);
        }
    }

    if (query_norm > 0.0) {
        for (const uint32_t doc : candidates) {
            const double doc_norm = index.document(doc).norm;
            scores[doc] = doc_norm > 0.0 ? scores[doc] / (query_norm * doc_norm) : 0.0;
        }
    } else {
        for (const uint32_t doc : candidates) scores[doc] = 0.0;
    }
    return true;
}

std::vector<ScoredDoc> select_top_k(const std::vector<uint32_t>& candidates,
                                    const std::vector<double>& scores, size_t k) {
    std::vector<ScoredDoc> result;
    if (k == 0 || candidates.empty()) return result;
    if (candidates.size() <= k) {
        result.reserve(candidates.size());
        for (const uint32_t doc : candidates) {
            if (doc >= scores.size()) throw "score vector too small";
            result.push_back({doc, scores[doc]});
        }
        std::sort(result.begin(), result.end(), better);
        return result;
    }

    result.reserve(k);
    for (const uint32_t doc : candidates) {
        if (doc >= scores.size()) throw "score vector too small";
        const ScoredDoc item{doc, scores[doc]};
        if (result.size() < k) {
            result.push_back(item);
            sift_up(result, result.size() - 1);
        } else if (better(item, result[0])) {
            result[0] = item;
            sift_down(result, 0);
        }
    }
    std::sort(result.begin(), result.end(), better);
    return result;
}

std::vector<ScoredDoc> sort_all(const std::vector<uint32_t>& candidates,
                                const std::vector<double>& scores) {
    std::vector<ScoredDoc> result;
    result.reserve(candidates.size());
    for (const uint32_t doc : candidates) {
        if (doc >= scores.size()) throw "score vector too small";
        result.push_back({doc, scores[doc]});
    }
    std::sort(result.begin(), result.end(), better);
    return result;
}

static SearchResult search_impl(const lab11::CompressedIndex& index, const std::string& query, const SearchOptions& options,
                    std::string& error) {
    SearchResult result;
    ParsedQuery parsed;
    if (!parse_query(query, parsed, error)) return result;
    result.mode = parsed.mode;

    std::vector<uint32_t> candidates;
    if (!collect_candidates(index, parsed, candidates, error)) return result;
    result.candidate_count = candidates.size();

    std::vector<double> scores;
    if (!score_candidates(index, parsed, candidates, options.scoring, scores, error)) return result;

    const size_t max_size = std::numeric_limits<size_t>::max();
    const size_t k = options.offset > max_size - options.limit ? max_size
                                                              : options.offset + options.limit;
    const std::vector<ScoredDoc> selected = select_top_k(candidates, scores, k);
    const size_t begin = std::min(options.offset, selected.size());
    const size_t end = std::min(selected.size(), begin + options.limit);

    std::vector<QueryWeight> weights;
    double query_norm = 0.0;
    if (options.explain && options.scoring != Scoring::Baseline) {
        build_query_weights(index, parsed.terms, options.scoring == Scoring::TfIdf, weights,
                            query_norm);
    }

    result.hits.reserve(end - begin);
    for (size_t i = begin; i < end; ++i) {
        RankedHit hit;
        hit.doc = selected[i].doc;
        hit.score = selected[i].score;
        if (options.explain && options.scoring != Scoring::Baseline) {
            for (const QueryWeight& weight : weights) {
                if (weight.term_id == UINT32_MAX) continue;
                std::vector<labv2::Posting> postings;
                index.postings(weight.term_id, postings);
                const auto it = std::lower_bound(
                    postings.begin(), postings.end(), hit.doc,
                    [](const labv2::Posting& posting, uint32_t doc) { return posting.doc < doc; });
                if (it == postings.end() || it->doc != hit.doc) continue;
                Contribution contribution;
                contribution.term = index.term_text(weight.term_id);
                contribution.tf = it->tf;
                contribution.idf = weight.idf;
                contribution.query_weight = weight.weight;
                contribution.document_weight = document_weight(it->tf);
                contribution.product = contribution.query_weight * contribution.document_weight;
                hit.contributions.push_back(std::move(contribution));
            }
        }
        result.hits.push_back(std::move(hit));
    }
    return result;
}


SearchResult search(const lab11::CompressedIndex& index, const std::string& query,
                    const SearchOptions& options, std::string& error) {
    try {
        return search_impl(index, query, options, error);
    } catch (const char* message) {
        error = message;
    } catch (const std::exception& exception) {
        error = exception.what();
    } catch (...) {
        error = "unexpected error during search";
    }
    return {};
}

}  // namespace lab13
