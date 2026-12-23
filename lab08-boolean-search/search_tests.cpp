#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "search.h"

static void put(std::ofstream& f, uint32_t x) {
    f.write(reinterpret_cast<const char*>(&x), 4);
}
static void str(std::ofstream& f, const char* x) {
    uint32_t n = (uint32_t)std::strlen(x);
    put(f, n);
    f.write(x, n);
}

static std::string fixture() {
    const std::string path = "search-tests.bin";
    std::ofstream f(path, std::ios::binary);
    put(f, 0x3149524d);
    put(f, 1);
    put(f, 0);
    put(f, 3);
    put(f, 3);
    str(f, "One");
    str(f, "one");
    str(f, "Two");
    str(f, "two");
    str(f, "Three");
    str(f, "three");
    str(f, "alpha");
    put(f, 1);
    put(f, 0);
    str(f, "beta");
    put(f, 2);
    put(f, 0);
    put(f, 1);
    str(f, "gamma");
    put(f, 1);
    put(f, 2);
    return path;
}

class SearchTest : public ::testing::Test {
   protected:
    SearchIndex x;
    void SetUp() override {
        auto p = fixture();
        std::string e;
        ASSERT_TRUE(x.load(p, e)) << e;
    }
    void TearDown() override { std::remove("search-tests.bin"); }
};
TEST_F(SearchTest, BooleanOperators) {
    std::string e;
    EXPECT_EQ(x.query("alpha", e), (std::vector<uint32_t>{0}));
    EXPECT_EQ(x.query("beta", e), (std::vector<uint32_t>{0, 1}));
    EXPECT_EQ(x.query("alpha || gamma", e), (std::vector<uint32_t>{0, 2}));
    EXPECT_EQ(x.query("!beta", e), (std::vector<uint32_t>{2}));
    EXPECT_EQ(x.query("(alpha || gamma) !beta", e), (std::vector<uint32_t>{2}));
}
TEST_F(SearchTest, ImplicitAndAndErrors) {
    std::string e;
    EXPECT_EQ(x.query("alpha beta", e), (std::vector<uint32_t>{0}));
    EXPECT_TRUE(x.query("(alpha", e).empty());
    EXPECT_FALSE(e.empty());
}

TEST_F(SearchTest, WhitespaceIsIgnoredAroundOperators) {
    std::string e;
    EXPECT_EQ(x.query("  alpha   &&   beta  ", e), (std::vector<uint32_t>{0}));
    EXPECT_TRUE(e.empty());
}

TEST_F(SearchTest, UnknownTermProducesEmptyResult) {
    std::string e;
    EXPECT_TRUE(x.query("unknown", e).empty());
    EXPECT_TRUE(e.empty());
}

TEST_F(SearchTest, DocumentMetadataIsLoaded) {
    EXPECT_EQ(x.document(0).title, "One");
    EXPECT_EQ(x.document(0).url, "one");
    EXPECT_EQ(x.document(2).title, "Three");
}

TEST_F(SearchTest, InvalidOperatorIsReported) {
    std::string e;
    EXPECT_TRUE(x.query("alpha && || beta", e).empty());
    EXPECT_FALSE(e.empty());
}
