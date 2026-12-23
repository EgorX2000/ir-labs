#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "index_compress.h"
#include "query.h"
#include "ranked_search.h"
#include "tfidf.h"

namespace fs = std::filesystem;
using namespace lab13;

namespace {

labv2::DocumentInput doc(const std::string& id, const std::string& text) {
    return labv2::DocumentInput{id, "title " + id, "https://example.test/" + id, text};
}

std::string temp_path(const std::string& name) {
    // Tests run from the build directory inside this lab; no system temp is used.
    return (fs::current_path() / ("lab13_" + name + ".bin")).string();
}

bool build_and_load(const std::string& name, const std::vector<labv2::DocumentInput>& documents,
                    lab11::CompressedIndex& index, labv2::IndexStats* stats = nullptr) {
    // Build the raw v2 index with lab 11's builder, compress it, and search the
    // compressed container: this is exactly the production path.
    const std::string raw_path = temp_path(name + "_raw");
    const std::string packed_path = temp_path(name + "_vb");
    std::string error;
    labv2::IndexStats local;
    if (!labv2::build_index(documents, raw_path, 0, local, error)) {
        ADD_FAILURE() << "build failed: " << error;
        return false;
    }
    if (stats) *stats = local;
    labv2::IndexV2 raw;
    if (!raw.load(raw_path, error)) {
        ADD_FAILURE() << "raw load failed: " << error;
        return false;
    }
    lab11::CompressStats compress_stats;
    if (!lab11::compress_index(raw_path, raw, lab11::Codec::Vb, packed_path, compress_stats,
                               error)) {
        ADD_FAILURE() << "compress failed: " << error;
        return false;
    }
    const bool loaded = index.load(packed_path, error);
    if (!loaded) ADD_FAILURE() << "load failed: " << error;
    fs::remove(raw_path);
    fs::remove(packed_path);
    return loaded;
}

std::vector<labv2::DocumentInput> three_documents() {
    return {doc("d0", "alpha beta beta gamma"), doc("d1", "alpha alpha delta"),
            doc("d2", "gamma gamma gamma gamma")};
}

SearchOptions all_results(Scoring scoring = Scoring::TfIdf) {
    SearchOptions options;
    options.limit = 100;
    options.scoring = scoring;
    return options;
}

}  // namespace

TEST(TfIdf, ManualScoreOnThreeDocuments) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("manual", three_documents(), index));

    std::string error;
    // Use an explicit OR here: free mode now follows lab 8 and treats a space
    // as AND. This keeps the manual two-document score check meaningful.
    const SearchResult result = search(index, "alpha || beta", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_EQ(result.candidate_count, 2u);
    ASSERT_EQ(result.hits.size(), 2u);

    const double idf_alpha = std::log2(3.0 / 2.0);
    const double idf_beta = std::log2(3.0 / 1.0);
    const double query_norm = std::sqrt(idf_alpha * idf_alpha + idf_beta * idf_beta);
    const double beta_weight = 1.0 + std::log2(2.0);

    const double dot0 = idf_alpha * 1.0 + idf_beta * beta_weight;
    const double norm0 = std::sqrt(1.0 + beta_weight * beta_weight + 1.0);
    const double dot1 = idf_alpha * beta_weight;
    const double norm1 = std::sqrt(beta_weight * beta_weight + 1.0);

    EXPECT_EQ(result.hits[0].doc, 0u);
    EXPECT_NEAR(result.hits[0].score, dot0 / (query_norm * norm0), 1e-12);
    EXPECT_EQ(result.hits[1].doc, 1u);
    EXPECT_NEAR(result.hits[1].score, dot1 / (query_norm * norm1), 1e-12);
    EXPECT_GT(result.hits[0].score, result.hits[1].score);
}

TEST(TfIdf, TfZeroAndRepeatedTerms) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("tfzero", three_documents(), index));

    std::string error;
    std::vector<uint32_t> candidates{0, 2};
    std::vector<double> scores;
    ParsedQuery query;
    ASSERT_TRUE(parse_query("alpha", query, error));
    ASSERT_TRUE(score_candidates(index, query, candidates, Scoring::TfIdf, scores, error));
    ASSERT_EQ(scores.size(), 3u);
    EXPECT_GT(scores[0], 0.0);
    EXPECT_EQ(scores[2], 0.0);

    ParsedQuery repeated;
    ASSERT_TRUE(parse_query("alpha alpha beta", repeated, error));
    ASSERT_EQ(repeated.terms.size(), 3u);
    std::vector<QueryWeight> weights;
    double norm = 0.0;
    build_query_weights(index, repeated.terms, true, weights, norm);
    bool found_alpha = false;
    for (const QueryWeight& weight : weights) {
        if (weight.term_id != UINT32_MAX && index.term_text(weight.term_id) == "alpha") {
            found_alpha = true;
            EXPECT_EQ(weight.qtf, 2u);
            EXPECT_NEAR(weight.weight, 2.0 * std::log2(3.0 / 2.0), 1e-12);
        }
    }
    EXPECT_TRUE(found_alpha);
    EXPECT_GT(norm, 0.0);
}

TEST(TfIdf, DfEqualsNMeansZeroIdf) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("dfn",
                               {doc("d0", "common x"), doc("d1", "common y"), doc("d2", "common z")},
                               index));
    uint32_t common = 0;
    ASSERT_TRUE(index.find_term("common", common));
    EXPECT_EQ(index.term_df(common), 3u);
    EXPECT_DOUBLE_EQ(index.idf(common), 0.0);

    std::string error;
    const SearchResult plain = search(index, "common", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_EQ(plain.candidate_count, 3u);
    ASSERT_EQ(plain.hits.size(), 3u);
    for (const RankedHit& hit : plain.hits) EXPECT_DOUBLE_EQ(hit.score, 0.0);
    EXPECT_EQ(plain.hits[0].doc, 0u);
    EXPECT_EQ(plain.hits[1].doc, 1u);
    EXPECT_EQ(plain.hits[2].doc, 2u);

    const SearchResult mixed = search(index, "common x", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_FALSE(mixed.hits.empty());
    EXPECT_EQ(mixed.hits[0].doc, 0u);
    EXPECT_GT(mixed.hits[0].score, 0.0);
}

TEST(TfIdf, ZeroNormDocumentIsSafe) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("zeronorm", {doc("empty", ""), doc("filled", "alpha")}, index));
    EXPECT_EQ(index.document(0).norm, 0.0);
    EXPECT_EQ(index.document(0).length, 0u);

    std::string error;
    ParsedQuery query;
    ASSERT_TRUE(parse_query("alpha", query, error));
    std::vector<double> scores;
    ASSERT_TRUE(score_candidates(index, query, {0, 1}, Scoring::TfIdf, scores, error));
    EXPECT_EQ(scores[0], 0.0);
    EXPECT_GT(scores[1], 0.0);
}

TEST(Query, UnknownTermAndEmptyQuery) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("unknown", three_documents(), index));

    std::string error;
    const SearchResult unknown = search(index, "nosuchterm", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(unknown.candidate_count, 0u);
    EXPECT_TRUE(unknown.hits.empty());

    error.clear();
    const SearchResult mixed = search(index, "nosuchterm || alpha", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(mixed.candidate_count, 2u);

    ParsedQuery parsed;
    error.clear();
    EXPECT_FALSE(parse_query("   ", parsed, error));
    EXPECT_EQ(error, "empty query");
}

TEST(Query, FreeAndBooleanModes) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("modes",
                               {doc("d0", "alpha beta"), doc("d1", "alpha"), doc("d2", "beta")},
                               index));

    std::string error;
    const SearchResult free = search(index, "alpha beta", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(free.mode, QueryMode::Free);
    EXPECT_EQ(free.candidate_count, 1u);
    ASSERT_EQ(free.hits.size(), 1u);
    EXPECT_EQ(free.hits[0].doc, 0u);

    const SearchResult strict = search(index, "alpha && beta", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(strict.mode, QueryMode::Boolean);
    EXPECT_EQ(strict.candidate_count, 1u);
    ASSERT_EQ(strict.hits.size(), 1u);
    EXPECT_EQ(strict.hits[0].doc, 0u);

    const SearchResult implicit_and = search(index, "alpha beta && beta", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(implicit_and.candidate_count, 1u);
    EXPECT_EQ(implicit_and.hits[0].doc, 0u);
}

TEST(Query, BooleanScoringIgnoresNegatedTerms) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("negation", three_documents(), index));

    std::string error;
    SearchOptions options = all_results();
    options.explain = true;

    const SearchResult positive = search(index, "alpha", options, error);
    ASSERT_TRUE(error.empty()) << error;

    const SearchResult negated = search(index, "alpha || !beta", options, error);
    ASSERT_TRUE(error.empty()) << error;

    std::vector<double> positive_scores(index.doc_count(), 0.0);
    for (const RankedHit& hit : positive.hits) positive_scores[hit.doc] = hit.score;

    bool checked_positive_doc = false;
    for (const RankedHit& hit : negated.hits) {
        if (hit.doc != 0 && hit.doc != 1) continue;
        checked_positive_doc = true;
        EXPECT_NEAR(hit.score, positive_scores[hit.doc], 1e-12);
        for (const Contribution& contribution : hit.contributions) {
            EXPECT_NE(contribution.term, "beta");
        }
    }
    EXPECT_TRUE(checked_positive_doc);

    const SearchResult only_negated = search(index, "!beta", options, error);
    ASSERT_TRUE(error.empty()) << error;
    for (const RankedHit& hit : only_negated.hits) {
        EXPECT_DOUBLE_EQ(hit.score, 0.0);
        EXPECT_TRUE(hit.contributions.empty());
    }
}

TEST(Query, OperatorPrecedenceAndParentheses) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load(
        "precedence",
        {doc("d0", "a b"), doc("d1", "a c"), doc("d2", "b c"), doc("d3", "a")}, index));

    std::string error;
    auto count = [&](const std::string& text) {
        const SearchResult result = search(index, text, all_results(), error);
        EXPECT_TRUE(error.empty()) << text << ": " << error;
        return result.candidate_count;
    };

    EXPECT_EQ(count("a || b && c"), 4u);
    EXPECT_EQ(count("(a || b) && c"), 2u);
    EXPECT_EQ(count("!a && b"), 1u);
    EXPECT_EQ(count("!(a && b)"), 3u);
    EXPECT_EQ(count("a && !c"), 2u);
    EXPECT_EQ(count("a b"), 1u);  // free mode follows lab 8: space means AND

    ParsedQuery parsed;
    error.clear();
    EXPECT_FALSE(parse_query("a &&", parsed, error));
    error.clear();
    EXPECT_FALSE(parse_query("(a", parsed, error));
    error.clear();
    EXPECT_FALSE(parse_query("()", parsed, error));
}

TEST(Ranking, LimitOffsetAndDeterministicTieBreak) {
    std::vector<labv2::DocumentInput> documents;
    for (int i = 0; i < 5; ++i) documents.push_back(doc("d" + std::to_string(i), "same"));

    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("ties", documents, index));

    SearchOptions options;
    options.limit = 2;
    options.offset = 1;
    std::string error;
    const SearchResult result = search(index, "same", options, error);
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_EQ(result.hits.size(), 2u);
    EXPECT_EQ(result.hits[0].doc, 1u);
    EXPECT_EQ(result.hits[1].doc, 2u);

    const SearchResult baseline = search(index, "same",
                                         SearchOptions{2, 1, Scoring::Baseline, false}, error);
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_EQ(baseline.hits.size(), 2u);
    EXPECT_EQ(baseline.hits[0].doc, 1u);
    EXPECT_EQ(baseline.hits[1].doc, 2u);
}

TEST(Ranking, TopKMatchesFullSort) {
    std::vector<uint32_t> candidates;
    std::vector<double> scores;
    for (uint32_t i = 0; i < 20; ++i) {
        candidates.push_back(i);
        scores.push_back(static_cast<double>((i * 7) % 11) / 11.0);
    }
    const std::vector<ScoredDoc> full = sort_all(candidates, scores);
    for (const size_t k : {1u, 5u, 10u, 25u}) {
        const std::vector<ScoredDoc> selected = select_top_k(candidates, scores, k);
        const size_t expected = std::min<size_t>(k, full.size());
        ASSERT_EQ(selected.size(), expected);
        for (size_t i = 0; i < expected; ++i) {
            EXPECT_EQ(selected[i].doc, full[i].doc) << "k=" << k << " i=" << i;
            EXPECT_DOUBLE_EQ(selected[i].score, full[i].score);
        }
    }
}

TEST(Query, Utf8AndInvalidInput) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("utf8",
                               {doc("ru0", "Привет мир"), doc("ru1", "привет тест")}, index));

    std::string error;
    const SearchResult upper = search(index, "ПРИВЕТ", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(upper.candidate_count, 2u);

    const SearchResult strict = search(index, "привет && мир", all_results(), error);
    ASSERT_TRUE(error.empty()) << error;
    EXPECT_EQ(strict.candidate_count, 1u);

    ParsedQuery parsed;
    error.clear();
    const std::string invalid("\xFF", 1);
    EXPECT_FALSE(parse_query(invalid, parsed, error));
    EXPECT_EQ(error, "invalid UTF-8 in query");

}

TEST(TfIdf, ExplainDecomposesScore) {
    lab11::CompressedIndex index;
    ASSERT_TRUE(build_and_load("explain", three_documents(), index));

    SearchOptions options;
    options.limit = 1;
    options.explain = true;
    std::string error;
    const SearchResult result = search(index, "alpha beta", options, error);
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_EQ(result.hits.size(), 1u);
    const RankedHit& hit = result.hits[0];
    ASSERT_EQ(hit.contributions.size(), 2u);

    double product_sum = 0.0;
    for (const Contribution& contribution : hit.contributions) {
        EXPECT_GT(contribution.product, 0.0);
        product_sum += contribution.product;
    }

    ParsedQuery parsed;
    ASSERT_TRUE(parse_query("alpha beta", parsed, error));
    std::vector<QueryWeight> weights;
    double query_norm = 0.0;
    build_query_weights(index, parsed.terms, true, weights, query_norm);
    EXPECT_NEAR(hit.score, product_sum / (query_norm * index.document(hit.doc).norm), 1e-12);
}
