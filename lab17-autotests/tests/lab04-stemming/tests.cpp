#include "search.h"
#include "json_output.h"

#include <gtest/gtest.h>
#include <memory>
#include <string_view>

namespace {
struct StemExample { std::string_view token, expected; };

constexpr StemExample snowball_examples[] = {
    {"абиссинию", "абиссин"}, {"абонировался", "абонирова"},
    {"абонируйся", "абонир"}, {"абрикосы", "абрикос"}, {"авиация", "авиац"},
    {"авторитеты", "авторитет"}, {"автомобили", "автомоб"}, {"автомобиль", "автомобил"},
    {"агрономии", "агроном"}, {"акварелью", "акварел"}, {"анализирующей", "анализир"},
    {"алмазах", "алмаз"}, {"ай", "а"}, {"ад", "ад"}, {"актрисой", "актрис"},
    {"вальдшнепа", "вальдшнеп"}, {"важностями", "важност"},
    {"делавшись", "дела"}, {"бегавшая", "бега"}, {"устойчивость", "устойчив"},
    {"новейшие", "нов"}, {"обновились", "обнов"}, {"падение", "паден"},
    {"", ""}, {"и", "и"}, {"рф", "рф"}, {"еж", "еж"}, {"usb-c", "usb-c"},
    {"rtx4090", "rtx4090"}, {"64-битный", "64-битный"}, {"во-первых", "во-первых"}
};

class RussianStemmerExamples : public testing::TestWithParam<StemExample> {};

TEST_P(RussianStemmerExamples, ProducesExpectedStem) {
    const auto& [token, expected] = GetParam();
    const size_t bytes = lab::stem_token(token.data(), token.size());
    SCOPED_TRACE(token);
    ASSERT_LE(bytes, token.size());
    EXPECT_EQ(token.substr(0, bytes), expected);
}

INSTANTIATE_TEST_SUITE_P(Snowball, RussianStemmerExamples, testing::ValuesIn(snowball_examples));

TEST(RussianStemmerTest, ReadsUtf8ViewWithoutNullTerminator) {
    constexpr char utf8_letter[] = u8"а";
    const char short_view[] = {utf8_letter[0], utf8_letter[1]};
    EXPECT_EQ(lab::stem_token(short_view, sizeof(short_view)), sizeof(short_view));
}

TEST(RussianStemmerTest, RespectsLengthOfTruncatedUtf8View) {
    constexpr char utf8_letter[] = u8"а";
    const char truncated[] = {utf8_letter[0]};
    EXPECT_EQ(lab::stem_token(truncated, sizeof(truncated)), sizeof(truncated));
}

void expect_search_results(size_t cache) {
    lab::Search search(1, 1, cache);
    search.prepare_query("q1", "охлаждение процессора");
    search.prepare_query("q2", "сталь");
    const char* docs[][2] = {
        {"01","Охлаждение процессора."}, {"02","Охлаждения процессоров."},
        {"03","Сталь защищает корпус."}, {"04","Стали использовать новый корпус."}
    };
    for (const auto& doc : docs)
        search.scan_document({doc[0], nullptr, "test", nullptr, doc[1], strlen(doc[1])});
    search.finish();
    const auto& q1 = search.prepared[0];
    EXPECT_EQ(q1.modes[0].count, 1u);
    EXPECT_EQ(q1.modes[1].count, 2u);
    EXPECT_EQ(q1.modes[0].stored, 0u);
    ASSERT_EQ(q1.modes[1].stored, 1u);
    EXPECT_STREQ(q1.modes[1].hits[0].id, "02");

    const auto& q2 = search.prepared[1];
    EXPECT_EQ(q2.modes[0].count, 1u);
    EXPECT_EQ(q2.modes[1].count, 2u);
    ASSERT_EQ(q2.modes[1].stored, 1u);
    EXPECT_STREQ(q2.modes[1].hits[0].id, "04");
}

TEST(StemmedSearchTest, FindsAndPaginatesMatchesWithCacheCollisions) {
    expect_search_results(1);
}

TEST(StemmedSearchTest, FindsAndPaginatesMatchesWithoutCache) {
    expect_search_results(0);
}

TEST(StemmedSearchTest, EmptyCorpusHasNoMatches) {
    lab::Search search(1, 0, 0);
    search.prepare_query("q", "мышь");
    search.finish();
    EXPECT_EQ(search.documents, 0u);
    EXPECT_EQ(search.prepared[0].modes[1].count, 0u);
}

TEST(JsonOutputTest, PreservesEscapesCyrillicAndEmptyContainers) {
    constexpr char input[] = R"json({"x":[ "цитата \"{,}\" \\path", {}, [] ], "items":0})json";
    constexpr char expected[] = R"json({
  "x": [
    "цитата \"{,}\" \\path",
    {},
    []
  ],
  "items": 0
})json";
    const std::unique_ptr<FILE, decltype(&fclose)> out(tmpfile(), fclose);
    ASSERT_NE(out, nullptr);
    ASSERT_TRUE(indent_json(out.get(), input, sizeof(input) - 1));
    ASSERT_EQ(fflush(out.get()), 0);
    rewind(out.get());
    char actual[sizeof(expected)] = {};
    const size_t bytes = fread(actual, 1, sizeof(actual), out.get());
    EXPECT_EQ(std::string_view(actual, bytes), expected);
}
}
