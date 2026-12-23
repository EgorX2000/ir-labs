#include <gtest/gtest.h>

#include <string_view>

#include "tokenizer.h"

namespace {
void expect_token(const TokenBuffer& tokens, size_t index,
                  std::string_view expected, size_t code_points) {
    const Token token = tokens.at(index);
    ASSERT_NE(token.data, nullptr);
    EXPECT_EQ(std::string_view(token.data, token.bytes), expected);
    EXPECT_EQ(token.code_points, code_points);
}

TEST(TokenizerTest, EmptyInputHasNoTokens) {
    TokenBuffer tokens;
    ASSERT_TRUE(tokens.tokenize(nullptr, 0));
    EXPECT_EQ(tokens.size(), 0u);
    EXPECT_EQ(tokens.at(0).data, nullptr);
}

TEST(TokenizerTest, RejectsTruncatedUtf8WithoutCallingSink) {
    const char malformed[] = {char(0xf0), char(0x9f)};
    bool called = false;
    const auto record = [](void* user, const char*, size_t, size_t) {
        *static_cast<bool*>(user) = true;
        return true;
    };
    EXPECT_FALSE(iter_tokens(malformed, sizeof(malformed), record, &called));
    EXPECT_FALSE(called);
}

TEST(TokenizerTest, RejectsEncodedSurrogate) {
    TokenBuffer tokens;
    const char surrogate[] = {char(0xed), char(0xa0), char(0x80)};
    EXPECT_FALSE(tokens.tokenize(surrogate, sizeof(surrogate)));
    EXPECT_EQ(tokens.size(), 0u);
}

TEST(TokenizerTest, RejectsNullPointerWithNonzeroLength) {
    TokenBuffer tokens;
    EXPECT_FALSE(tokens.tokenize(nullptr, 1));
}

TEST(TokenizerTest, RejectsNullSink) {
    EXPECT_FALSE(iter_tokens("a", 1, nullptr, nullptr));
}

TEST(TokenizerTest, RejectsLengthBeyondLimit) {
    TokenBuffer tokens;
    EXPECT_FALSE(tokens.tokenize("a", 2147483647u));
}

TEST(TokenizerTest, SinkCanStopAfterFirstToken) {
    int visits = 0;
    const auto stop = [](void* user, const char*, size_t, size_t) {
        ++*static_cast<int*>(user);
        return false;
    };
    EXPECT_FALSE(iter_tokens("a b", 3, stop, &visits));
    EXPECT_EQ(visits, 1);
}

TEST(TokenizerTest, EmbeddedNulSeparatesTokens) {
    TokenBuffer tokens;
    const char text[] = {'a', 0, 'b'};
    ASSERT_TRUE(tokens.tokenize(text, sizeof(text)));
    ASSERT_EQ(tokens.size(), 2u);
    expect_token(tokens, 0, "a", 1);
    expect_token(tokens, 1, "b", 1);
}

TEST(TokenizerTest, NormalizesUnicodeAndSplitsAtEmoji) {
    TokenBuffer tokens;
    constexpr char text[] = "𐐀😀ёж";
    ASSERT_TRUE(tokens.tokenize(text, sizeof(text) - 1));
    ASSERT_EQ(tokens.size(), 2u);
    expect_token(tokens, 0, "𐐨", 1);
    expect_token(tokens, 1, "еж", 2);
}

TEST(TokenizerTest, NewDocumentReplacesPreviousTokens) {
    TokenBuffer tokens;
    ASSERT_TRUE(tokens.tokenize("one two", 7));
    ASSERT_EQ(tokens.size(), 2u);
    ASSERT_TRUE(tokens.tokenize("DDR5", 4));
    ASSERT_EQ(tokens.size(), 1u);
    expect_token(tokens, 0, "ddr5", 4);
    EXPECT_EQ(tokens.at(1).data, nullptr);
}

TEST(TokenizerTest, LowercasingCanExpandToken) {
    TokenBuffer tokens;
    constexpr char text[] = "İ";
    ASSERT_TRUE(tokens.tokenize(text, sizeof(text) - 1));
    expect_token(tokens, 0, "i̇", 2);
}

TEST(TokenizerTest, TokenizesShortReview) {
    TokenBuffer tokens;
    constexpr char text[] =
        "На столе — новый ноутбук. Wi-Fi работает, батарея держит 3,5 часа.";
    ASSERT_TRUE(tokens.tokenize(text, sizeof(text) - 1));
    ASSERT_EQ(tokens.size(), 10u);
    expect_token(tokens, 0, "на", 2);
    expect_token(tokens, 1, "столе", 5);
    expect_token(tokens, 2, "новый", 5);
    expect_token(tokens, 3, "ноутбук", 7);
    expect_token(tokens, 4, "wi-fi", 5);
    expect_token(tokens, 5, "работает", 8);
    expect_token(tokens, 6, "батарея", 7);
    expect_token(tokens, 7, "держит", 6);
    expect_token(tokens, 8, "3.5", 3);
    expect_token(tokens, 9, "часа", 4);
}

TEST(TokenizerTest, PreservesRepeatedWordsInText) {
    TokenBuffer tokens;
    constexpr char text[] =
        "— Маяковский, а что вы всё подтягиваете штаны? Смотреть противно! "
        "— А будет приятнее, если они с меня свалятся?";
    ASSERT_TRUE(tokens.tokenize(text, sizeof(text) - 1));
    ASSERT_EQ(tokens.size(), 17u);
    expect_token(tokens, 0, "маяковский", 10);
    expect_token(tokens, 1, "а", 1);
    expect_token(tokens, 2, "что", 3);
    expect_token(tokens, 3, "вы", 2);
    expect_token(tokens, 4, "все", 3);
    expect_token(tokens, 5, "подтягиваете", 12);
    expect_token(tokens, 6, "штаны", 5);
    expect_token(tokens, 7, "смотреть", 8);
    expect_token(tokens, 8, "противно", 8);
    expect_token(tokens, 9, "а", 1);
    expect_token(tokens, 10, "будет", 5);
    expect_token(tokens, 11, "приятнее", 8);
    expect_token(tokens, 12, "если", 4);
    expect_token(tokens, 13, "они", 3);
    expect_token(tokens, 14, "с", 1);
    expect_token(tokens, 15, "меня", 4);
    expect_token(tokens, 16, "свалятся", 8);
}

TEST(TokenizerTest, ClearEmptiesTokenBuffer) {
    TokenBuffer tokens;
    ASSERT_TRUE(tokens.tokenize("a", 1));
    ASSERT_EQ(tokens.size(), 1u);
    tokens.clear();
    EXPECT_EQ(tokens.size(), 0u);
    EXPECT_EQ(tokens.at(0).data, nullptr);
}
}  // namespace
