#include "index.h"
#include <gtest/gtest.h>
#include <cstdio>
#include <cstdint>

TEST(BooleanIndex, CountsUniqueTermsAndTokens) {
    Index* x = index_create();
    char error[512] = {};
    ASSERT_TRUE(index_add_document(x, "One", "https://one", "Alpha alpha beta", 16, error)) << error;
    ASSERT_TRUE(index_add_document(x, "Two", "https://two", "beta gamma", 10, error)) << error;
    EXPECT_EQ(index_documents(x), 2u);
    EXPECT_EQ(index_terms(x), 3u);
    EXPECT_EQ(index_tokens(x), 5u);
    index_destroy(x);
}

TEST(BooleanIndex, WritesBinaryHeaderAndRejectsInvalidUtf8) {
    Index* x = index_create();
    char error[512] = {};
    const char bad[] = {char(0xff), 0};
    EXPECT_FALSE(index_add_document(x, "bad", "url", bad, 1, error));
    ASSERT_TRUE(index_add_document(x, "Title", "url", "term", 4, error));
    ASSERT_TRUE(index_write(x, "index-tests.bin", error)) << error;
    FILE* f = std::fopen("index-tests.bin", "rb");
    ASSERT_NE(f, nullptr);
    uint32_t magic = 0;
    ASSERT_EQ(std::fread(&magic, sizeof magic, 1, f), 1u);
    EXPECT_EQ(magic, 0x3149524du);
    std::fclose(f);
    std::remove("index-tests.bin");
    index_destroy(x);
}

TEST(BooleanIndex, EmptyDocumentIsAccepted) {
    Index* x = index_create();
    char error[512] = {};
    ASSERT_TRUE(index_add_document(x, "Empty", "url", "", 0, error)) << error;
    EXPECT_EQ(index_documents(x), 1u);
    EXPECT_EQ(index_tokens(x), 0u);
    EXPECT_EQ(index_terms(x), 0u);
    index_destroy(x);
}

TEST(BooleanIndex, CaseInsensitiveTermsAreMerged) {
    Index* x = index_create();
    char error[512] = {};
    ASSERT_TRUE(index_add_document(x, "Title", "url", "Word WORD word", 14, error)) << error;
    EXPECT_EQ(index_terms(x), 1u);
    EXPECT_EQ(index_tokens(x), 3u);
    index_destroy(x);
}

TEST(BooleanIndex, RepeatedDocumentsKeepTheirOwnIds) {
    Index* x = index_create();
    char error[512] = {};
    ASSERT_TRUE(index_add_document(x, "One", "one", "shared", 6, error));
    ASSERT_TRUE(index_add_document(x, "Two", "two", "shared", 6, error));
    EXPECT_EQ(index_documents(x), 2u);
    EXPECT_EQ(index_terms(x), 1u);
    index_destroy(x);
}

TEST(BooleanIndex, StatisticsTrackInputBytes) {
    Index* x = index_create();
    char error[512] = {};
    ASSERT_TRUE(index_add_document(x, "One", "one", "abc", 3, error));
    ASSERT_TRUE(index_add_document(x, "Two", "two", "12345", 5, error));
    EXPECT_EQ(index_bytes(x), 8u);
    index_destroy(x);
}
