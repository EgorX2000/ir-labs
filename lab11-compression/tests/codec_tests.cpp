#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "codec.h"
#include "index_v2.h"

namespace {

using lab11::Codec;

std::vector<uint32_t> boundary_values() {
    return {0u,
            1u,
            2u,
            3u,
            126u,
            127u,
            128u,
            129u,
            16383u,
            16384u,
            16385u,
            (1u << 21) - 1u,
            1u << 21,
            (1u << 28) - 1u,
            1u << 28,
            (1u << 28) + 1u,
            0xFFFFFFFFu};
}

void check_roundtrip(Codec codec, const std::vector<uint32_t>& values) {
    std::vector<uint8_t> encoded;
    std::string error;
    ASSERT_TRUE(lab11::encode_values(codec, values.data(), values.size(), encoded, error))
        << lab11::codec_name(codec) << ": " << error;

    std::vector<uint32_t> decoded;
    size_t consumed = 0;
    ASSERT_TRUE(lab11::decode_values(codec, encoded.data(), encoded.size(), values.size(),
                                     decoded, consumed, error))
        << lab11::codec_name(codec) << ": " << error;
    EXPECT_EQ(consumed, encoded.size()) << lab11::codec_name(codec);
    EXPECT_EQ(decoded, values) << lab11::codec_name(codec);
}

std::vector<uint32_t> random_values(size_t count, uint32_t limit, uint32_t seed) {
    std::mt19937 generator(seed);
    std::uniform_int_distribution<uint32_t> distribution(0, limit);
    std::vector<uint32_t> values;
    values.reserve(count);
    for (size_t i = 0; i < count; ++i) values.push_back(distribution(generator));
    return values;
}

}  // namespace

TEST(Codec, NamesAndParsing) {
    EXPECT_STREQ(lab11::codec_name(Codec::None), "none");
    EXPECT_STREQ(lab11::codec_name(Codec::Vb), "vb");
    EXPECT_STREQ(lab11::codec_name(Codec::Gamma), "gamma");
    EXPECT_STREQ(lab11::codec_name(Codec::Simple9), "simple9");
    Codec codec = Codec::None;
    EXPECT_TRUE(lab11::parse_codec("gamma", codec));
    EXPECT_EQ(codec, Codec::Gamma);
    EXPECT_FALSE(lab11::parse_codec("bogus", codec));
}

TEST(Codec, FlagsRoundTrip) {
    for (const Codec codec : {Codec::None, Codec::Vb, Codec::Gamma, Codec::Simple9}) {
        const uint32_t flags = lab11::flags_with_codec(labv2::kFlagStemming, codec);
        EXPECT_EQ(lab11::codec_from_flags(flags), codec);
        EXPECT_NE(flags & labv2::kFlagStemming, 0u);
    }
}

TEST(Codec, VbBoundaries) {
    check_roundtrip(Codec::Vb, boundary_values());
}

TEST(Codec, GammaBoundaries) {
    check_roundtrip(Codec::Gamma, boundary_values());
}

TEST(Codec, Simple9Boundaries) {
    check_roundtrip(Codec::Simple9, boundary_values());
}

TEST(Codec, RawBoundaries) {
    check_roundtrip(Codec::None, boundary_values());
}

TEST(Codec, EmptyLists) {
    for (const Codec codec : {Codec::None, Codec::Vb, Codec::Gamma, Codec::Simple9}) {
        std::vector<uint8_t> encoded;
        std::string error;
        ASSERT_TRUE(lab11::encode_values(codec, nullptr, 0, encoded, error));
        EXPECT_TRUE(encoded.empty());
        std::vector<uint32_t> decoded{7u};
        size_t consumed = 1;
        ASSERT_TRUE(lab11::decode_values(codec, encoded.data(), encoded.size(), 0, decoded,
                                         consumed, error));
        EXPECT_TRUE(decoded.empty());
        EXPECT_EQ(consumed, 0u);
    }
}

TEST(Codec, SingleValues) {
    for (const uint32_t value : {0u, 1u, 127u, 128u, 16384u, 0xFFFFFFFFu}) {
        for (const Codec codec : {Codec::None, Codec::Vb, Codec::Gamma, Codec::Simple9}) {
            check_roundtrip(codec, {value});
        }
    }
}

TEST(Codec, RandomValuesFixedSeed) {
    const std::vector<uint32_t> values = random_values(10000, 0xFFFFFFFFu, 20261130u);
    for (const Codec codec : {Codec::None, Codec::Vb, Codec::Gamma, Codec::Simple9}) {
        check_roundtrip(codec, values);
    }
}

TEST(Codec, RandomSmallGapsFixedSeed) {
    const std::vector<uint32_t> values = random_values(5000, 4096u, 42u);
    for (const Codec codec : {Codec::None, Codec::Vb, Codec::Gamma, Codec::Simple9}) {
        check_roundtrip(codec, values);
    }
}

TEST(Codec, DocIdsAndTfLists) {
    const std::vector<uint32_t> docs = {0u, 1u, 2u, 5u, 127u, 128u, 45232u};
    const std::vector<uint32_t> tfs = {1u, 1u, 2u, 3u, 1u, 127u, 1000u};
    for (const Codec codec : {Codec::None, Codec::Vb, Codec::Gamma, Codec::Simple9}) {
        check_roundtrip(codec, docs);
        check_roundtrip(codec, tfs);
    }
}

TEST(Codec, TruncatedVbFails) {
    std::vector<uint8_t> encoded;
    const uint32_t value = 0xFFFFFFFFu;
    lab11::vb_encode(&value, 1, encoded);
    ASSERT_GT(encoded.size(), 1u);
    encoded.pop_back();
    std::vector<uint32_t> decoded;
    size_t consumed = 0;
    std::string error;
    EXPECT_FALSE(lab11::vb_decode(encoded.data(), encoded.size(), 1, decoded, consumed, error));
    EXPECT_FALSE(error.empty());
}

TEST(Codec, VbOverflowFails) {
    const uint8_t bytes[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x10};
    std::vector<uint32_t> decoded;
    size_t consumed = 0;
    std::string error;
    EXPECT_FALSE(lab11::vb_decode(bytes, sizeof(bytes), 1, decoded, consumed, error));
    EXPECT_FALSE(error.empty());
}

TEST(Codec, TruncatedGammaFails) {
    std::vector<uint8_t> encoded;
    const uint32_t value = 4096u;
    lab11::gamma_encode(&value, 1, encoded);
    ASSERT_FALSE(encoded.empty());
    encoded.pop_back();
    std::vector<uint32_t> decoded;
    size_t consumed = 0;
    std::string error;
    EXPECT_FALSE(
        lab11::gamma_decode(encoded.data(), encoded.size(), 1, decoded, consumed, error));
    EXPECT_FALSE(error.empty());
}

TEST(Codec, TruncatedSimple9Fails) {
    std::vector<uint8_t> encoded;
    const uint32_t values[] = {1u, 2u, 3u};
    lab11::simple9_encode(values, 3, encoded);
    ASSERT_GE(encoded.size(), 4u);
    encoded.resize(encoded.size() - 2);
    std::vector<uint32_t> decoded;
    size_t consumed = 0;
    std::string error;
    EXPECT_FALSE(lab11::simple9_decode(encoded.data(), encoded.size(), 3, decoded, consumed,
                                       error));
    EXPECT_FALSE(error.empty());
}

TEST(Codec, InvalidSimple9ControlFails) {
    const uint8_t bytes[] = {0x00, 0x00, 0x00, 0x90};  // control 9 is unused
    std::vector<uint32_t> decoded;
    size_t consumed = 0;
    std::string error;
    EXPECT_FALSE(lab11::simple9_decode(bytes, sizeof(bytes), 1, decoded, consumed, error));
    EXPECT_FALSE(error.empty());
}

TEST(Codec, TooManyValuesFails) {
    std::vector<uint8_t> encoded;
    lab11::vb_encode(nullptr, 0, encoded);
    std::vector<uint32_t> decoded;
    size_t consumed = 0;
    std::string error;
    EXPECT_FALSE(lab11::vb_decode(encoded.data(), encoded.size(), 1, decoded, consumed, error));
}

TEST(Codec, LargeList) {
    const std::vector<uint32_t> values = random_values(200000, 100000u, 7u);
    for (const Codec codec : {Codec::Vb, Codec::Gamma, Codec::Simple9}) {
        check_roundtrip(codec, values);
    }
}
