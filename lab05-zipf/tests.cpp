#include "frequencies.h"
#include <gtest/gtest.h>
#include <memory>
#include <stdlib.h>
#include <string.h>
#include <string_view>

namespace {
struct Ranked {
    const Term** values;
    ~Ranked() { free(values); }
};

TEST(ZipfTest, CountsRepeatedOccurrencesAndSortsTies) {
    TermTable table;
    const char first[] = "Ёлка USB-C елка.";
    const char second[] = "USB-C и 3,5 и";
    ASSERT_TRUE(count_text(table, first, sizeof(first) - 1));
    ASSERT_TRUE(count_text(table, second, sizeof(second) - 1));
    EXPECT_EQ(table.total(), 7u);
    ASSERT_EQ(table.size(), 4u);
    Ranked ranked{rank_terms(table)};
    ASSERT_NE(ranked.values, nullptr);
    const char* expected[] = {"usb-c", "елка", "и", "3.5"};
    for (size_t i = 0; i < 4; ++i) {
        SCOPED_TRACE(i);
        EXPECT_STREQ(ranked.values[i]->text, expected[i]);
        EXPECT_EQ(ranked.values[i]->count, i < 3 ? 2u : 1u);
    }
    Description d{};
    ASSERT_TRUE(describe(ranked.values, table.size(), d));
    EXPECT_EQ(d.tokens, 7u);
    EXPECT_EQ(d.k, 2u);
    EXPECT_EQ(d.singletons, 1u);
    EXPECT_EQ(d.first_singleton_rank, 4u);
    EXPECT_NEAR(zipf_frequency(d.k, 4), 0.5, 1e-12);
}

TEST(ZipfTest, AcceptsEmptyTextAndRejectsInvalidUtf8) {
    TermTable table;
    EXPECT_TRUE(count_text(table, "", 0));
    EXPECT_FALSE(count_text(table, "\xC0\xAF", 2));
    EXPECT_EQ(table.size(), 0u);
    EXPECT_EQ(table.total(), 0u);
    Ranked ranked{rank_terms(table)};
    EXPECT_EQ(ranked.values, nullptr);
    Description d{};
    EXPECT_FALSE(describe(nullptr, 0, d));
}

TEST(ZipfTest, TableGrowthPreservesOwnedTerms) {
    TermTable table;
    char word[16];
    for (unsigned i = 0; i < 1024; ++i) {
        const int n = snprintf(word, sizeof word, "t%04u", i);
        SCOPED_TRACE(i);
        ASSERT_EQ(n, 5);
        ASSERT_TRUE(table.add(word, 5));
    }
    EXPECT_FALSE(table.add(word, SIZE_MAX));
    ASSERT_TRUE(table.add("t0000", 5));
    Ranked ranked{rank_terms(table)};
    ASSERT_NE(ranked.values, nullptr);
    ASSERT_EQ(table.size(), 1024u);
    EXPECT_EQ(table.total(), 1025u);
    for (unsigned i = 0; i < 1024; ++i) {
        SCOPED_TRACE(i);
        snprintf(word, sizeof word, "t%04u", i);
        EXPECT_STREQ(ranked.values[i]->text, word);
        EXPECT_EQ(ranked.values[i]->count, i ? 1u : 2u);
    }
}

TEST(ZipfTest, DescribesSingleTermAndWritesCsv) {
    TermTable table;
    ASSERT_TRUE(count_text(table, "a a a", 5));
    ASSERT_EQ(table.size(), 1u);
    Ranked ranked{rank_terms(table)};
    ASSERT_NE(ranked.values, nullptr);
    Description d{};
    ASSERT_TRUE(describe(ranked.values, 1, d));
    EXPECT_EQ(d.k, 3u);
    EXPECT_EQ(d.tokens, 3u);
    EXPECT_EQ(d.singletons, 0u);
    EXPECT_EQ(d.first_singleton_rank, 0u);
    ASSERT_EQ(d.band_count, 1u);
    EXPECT_DOUBLE_EQ(d.bands[0].median_ratio, 1.0);
    EXPECT_DOUBLE_EQ(d.bands[0].within_factor_two, 1.0);

    const std::unique_ptr<FILE, decltype(&fclose)> out(tmpfile(), fclose);
    ASSERT_NE(out, nullptr);
    const char expected[] = "rank,term,frequency,zipf_frequency\n1,\"a\",3,3\n";
    char buffer[sizeof expected]{};
    ASSERT_TRUE(write_table(out.get(), ranked.values, 1, d.k));
    ASSERT_EQ(fflush(out.get()), 0);
    rewind(out.get());
    const size_t size = fread(buffer, 1, sizeof(buffer), out.get());
    EXPECT_EQ(std::string_view(buffer, size), expected);
}

TEST(ZipfTest, PreservesDocumentBoundariesAndCalculatesMedians) {
    TermTable table;
    ASSERT_TRUE(count_text(table, "a", 1));
    ASSERT_TRUE(count_text(table, "aa", 2));
    constexpr char text[] = "а б б б б a a a a a";
    ASSERT_TRUE(count_text(table, text, sizeof(text) - 1));
    Ranked ranked{rank_terms(table)};
    ASSERT_NE(ranked.values, nullptr);
    ASSERT_EQ(table.size(), 4u);
    EXPECT_STREQ(ranked.values[2]->text, "aa");
    EXPECT_STREQ(ranked.values[3]->text, "а");
    Description d{};
    ASSERT_TRUE(describe(ranked.values, table.size(), d));
    ASSERT_EQ(d.band_count, 3u);
    EXPECT_EQ(d.bands[1].first_rank, 2u);
    EXPECT_EQ(d.bands[1].last_rank, 2u);
    EXPECT_NEAR(d.bands[1].median_ratio, 8.0 / 6.0, 1e-12);
    EXPECT_NEAR(d.bands[2].median_ratio, 7.0 / 12.0, 1e-12);
}
}
