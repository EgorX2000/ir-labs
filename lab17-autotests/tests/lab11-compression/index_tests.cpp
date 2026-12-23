#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "codec.h"
#include "compressed_index.h"
#include "dictionary_codec.h"
#include "index_compress.h"
#include "index_v2.h"

namespace fs = std::filesystem;
using lab11::Codec;

namespace {

std::string temp_path(const std::string& name) {
    static std::atomic<unsigned> counter{0};
    return (fs::current_path() /
            ("lab11_" + name + "_" + std::to_string(counter.fetch_add(1)) + ".bin"))
        .string();
}

std::vector<uint8_t> read_bytes(const std::string& path) {
    std::ifstream input(fs::u8path(path), std::ios::binary | std::ios::ate);
    if (!input) return {};
    const std::streamoff size = input.tellg();
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    input.seekg(0);
    if (size > 0) input.read(reinterpret_cast<char*>(bytes.data()), size);
    return bytes;
}

void write_bytes(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream output(fs::u8path(path), std::ios::binary | std::ios::trunc);
    if (!bytes.empty()) {
        output.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
    }
}

void put_u32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        bytes[offset + static_cast<size_t>(i)] = static_cast<uint8_t>((value >> (8 * i)) & 0xFFu);
    }
}

uint64_t get_u64(const std::vector<uint8_t>& bytes, size_t offset) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        value |= static_cast<uint64_t>(bytes[offset + static_cast<size_t>(i)]) << (8 * i);
    }
    return value;
}

std::vector<labv2::DocumentInput> tiny_documents() {
    return {
        {"d0", "Alpha title", "https://example.test/0", "alpha beta beta gamma"},
        {"d1", "Beta title", "https://example.test/1", "alpha alpha delta"},
        {"d2", "Gamma title", "https://example.test/2", "gamma gamma gamma gamma"},
    };
}

bool build_tiny(labv2::IndexV2& index, std::string& path, std::string& error) {
    path = temp_path("tiny_raw");
    labv2::IndexStats stats;
    if (!labv2::build_index(tiny_documents(), path, 0, stats, error)) return false;
    return index.load(path, error);
}

void verify_codec(Codec codec) {
    labv2::IndexV2 raw;
    std::string raw_path;
    std::string error;
    ASSERT_TRUE(build_tiny(raw, raw_path, error)) << error;

    const std::string compressed_path = temp_path(std::string("tiny_") + lab11::codec_name(codec));
    lab11::CompressStats stats;
    ASSERT_TRUE(lab11::compress_index(raw_path, raw, codec, compressed_path, stats, error))
        << error;

    lab11::CompressedIndex compressed;
    ASSERT_TRUE(compressed.load(compressed_path, error)) << error;
    EXPECT_EQ(compressed.codec(), codec);
    EXPECT_EQ(compressed.doc_count(), raw.doc_count());
    EXPECT_EQ(compressed.term_count(), raw.term_count());
    EXPECT_EQ(compressed.total_postings(), raw.total_postings());

    for (uint32_t i = 0; i < raw.doc_count(); ++i) {
        EXPECT_EQ(compressed.document(i).id, raw.document(i).id);
        EXPECT_EQ(compressed.document(i).title, raw.document(i).title);
        EXPECT_EQ(compressed.document(i).url, raw.document(i).url);
        EXPECT_EQ(compressed.document(i).length, raw.document(i).length);
        EXPECT_EQ(compressed.document(i).norm, raw.document(i).norm);
    }

    std::vector<labv2::Posting> expected;
    std::vector<labv2::Posting> actual;
    for (uint32_t id = 0; id < raw.term_count(); ++id) {
        const std::string& text = raw.term_text(id);
        uint32_t compressed_id = 0;
        ASSERT_TRUE(compressed.find_term(text, compressed_id)) << text;
        EXPECT_EQ(compressed.term_df(compressed_id), raw.term_df(id)) << text;
        raw.postings(id, expected);
        ASSERT_TRUE(compressed.postings(compressed_id, actual, error)) << error;
        ASSERT_EQ(actual.size(), expected.size()) << text;
        for (size_t i = 0; i < expected.size(); ++i) {
            EXPECT_EQ(actual[i].doc, expected[i].doc) << text;
            EXPECT_EQ(actual[i].tf, expected[i].tf) << text;
        }
    }

    const auto sizes = compressed.sections();
    EXPECT_EQ(sizes.header + sizes.documents + sizes.dictionary + sizes.postings, sizes.total);

    fs::remove(fs::u8path(raw_path));
    fs::remove(fs::u8path(compressed_path));
}

}  // namespace

TEST(Index, CompressAndReadVb) { verify_codec(Codec::Vb); }
TEST(Index, CompressAndReadGamma) { verify_codec(Codec::Gamma); }
TEST(Index, CompressAndReadSimple9) { verify_codec(Codec::Simple9); }

TEST(Index, NoneIsByteIdenticalCopy) {
    labv2::IndexV2 raw;
    std::string raw_path;
    std::string error;
    ASSERT_TRUE(build_tiny(raw, raw_path, error)) << error;
    const std::string copy_path = temp_path("tiny_none");
    lab11::CompressStats stats;
    ASSERT_TRUE(lab11::compress_index(raw_path, raw, Codec::None, copy_path, stats, error))
        << error;
    const std::vector<uint8_t> original = read_bytes(raw_path);
    const std::vector<uint8_t> copy = read_bytes(copy_path);
    EXPECT_EQ(copy, original);

    lab11::CompressedIndex compressed;
    ASSERT_TRUE(compressed.load(copy_path, error)) << error;
    EXPECT_EQ(compressed.codec(), Codec::None);
    fs::remove(fs::u8path(raw_path));
    fs::remove(fs::u8path(copy_path));
}

TEST(Index, BuildsAndReadsAllRequiredFields) {
    labv2::IndexV2 index;
    labv2::IndexStats stats;
    const std::string path = temp_path("format");
    std::string error;
    ASSERT_TRUE(labv2::build_index(tiny_documents(), path, 0, stats, error)) << error;
    ASSERT_TRUE(index.load(path, error)) << error;

    EXPECT_EQ(stats.documents, 3u);
    EXPECT_EQ(stats.terms, 4u);
    EXPECT_EQ(stats.tokens, 11u);
    EXPECT_EQ(stats.postings, 6u);
    EXPECT_EQ(index.doc_count(), 3u);
    EXPECT_EQ(index.term_count(), 4u);
    EXPECT_EQ(index.total_tokens(), 11u);
    EXPECT_EQ(index.total_postings(), 6u);
    EXPECT_FALSE(index.has_stemming());
    EXPECT_NEAR(index.average_document_length(), 11.0 / 3.0, 1e-12);

    EXPECT_EQ(index.document(0).id, "d0");
    EXPECT_EQ(index.document(0).title, "Alpha title");
    EXPECT_EQ(index.document(0).url, "https://example.test/0");
    EXPECT_EQ(index.document(0).length, 4u);
    EXPECT_NEAR(index.document(0).norm, std::sqrt(6.0), 1e-12);

    uint32_t id = 0;
    ASSERT_TRUE(index.find_term("alpha", id));
    EXPECT_EQ(index.term_df(id), 2u);
    ASSERT_TRUE(index.find_term("beta", id));
    EXPECT_EQ(index.term_df(id), 1u);

    std::vector<labv2::Posting> postings;
    ASSERT_TRUE(index.find_term("beta", id));
    index.postings(id, postings);
    ASSERT_EQ(postings.size(), 1u);
    EXPECT_EQ(postings[0].doc, 0u);
    EXPECT_EQ(postings[0].tf, 2u);
    fs::remove(fs::u8path(path));
}

TEST(Index, RejectsBrokenAndIncompatibleFiles) {
    const std::string good = temp_path("good");
    std::string error;
    labv2::IndexStats stats;
    ASSERT_TRUE(labv2::build_index(tiny_documents(), good, 0, stats, error)) << error;

    std::ifstream input(fs::u8path(good), std::ios::binary | std::ios::ate);
    ASSERT_TRUE(input.good());
    const std::streamsize size = input.tellg();
    input.seekg(0);
    std::vector<char> bytes(static_cast<size_t>(size));
    input.read(bytes.data(), size);
    input.close();

    const auto write = [](const std::string& path, const std::vector<char>& data) {
        std::ofstream out(fs::u8path(path), std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    };

    labv2::IndexV2 index;
    std::vector<char> broken = bytes;
    broken[0] = static_cast<char>(broken[0] ^ 0x7F);
    const std::string bad_magic = temp_path("bad_magic");
    write(bad_magic, broken);
    EXPECT_FALSE(index.load(bad_magic, error));
    EXPECT_EQ(error, "bad index magic");

    broken = bytes;
    broken[4] = 3;
    const std::string bad_version = temp_path("bad_version");
    write(bad_version, broken);
    EXPECT_FALSE(index.load(bad_version, error));
    EXPECT_EQ(error, "unsupported index version");

    broken = bytes;
    for (size_t i = 32; i < 40; ++i) broken[i] = static_cast<char>(0xFF);
    const std::string bad_postings = temp_path("bad_postings");
    write(bad_postings, broken);
    EXPECT_FALSE(index.load(bad_postings, error));
    EXPECT_EQ(error, "bad postings bounds");

    broken.assign(bytes.begin(), bytes.begin() + 50);
    const std::string truncated = temp_path("truncated");
    write(truncated, broken);
    EXPECT_FALSE(index.load(truncated, error));
    EXPECT_EQ(error, "index too small");

    EXPECT_TRUE(index.load(good, error)) << error;
    EXPECT_EQ(index.doc_count(), 3u);
    for (const std::string& path : {good, bad_magic, bad_version, bad_postings, truncated})
        fs::remove(fs::u8path(path));
}

TEST(Index, RejectsInvalidUtf8Document) {
    labv2::IndexStats stats;
    std::string error;
    const std::string invalid("\xFF", 1);
    const std::vector<labv2::DocumentInput> documents = {
        {"bad", "title", "https://example.test/bad", invalid}};
    EXPECT_FALSE(labv2::build_index(documents, temp_path("badutf8"), 0, stats, error));
    EXPECT_NE(error.find("invalid UTF-8"), std::string::npos);
}

TEST(Dictionary, Empty) {
    std::vector<uint8_t> encoded;
    std::string error;
    ASSERT_TRUE(lab11::encode_dictionary({}, {}, {}, {}, {}, 8, encoded, error)) << error;
    EXPECT_EQ(encoded.size(), 16u);
    std::vector<std::string> terms;
    std::vector<uint32_t> df, doc_bytes, tf_bytes;
    std::vector<uint64_t> offsets;
    uint32_t block_size = 0;
    uint64_t strings_bytes = 1;
    ASSERT_TRUE(lab11::decode_dictionary(encoded.data(), encoded.size(), terms, df, doc_bytes,
                                         tf_bytes, offsets, block_size, strings_bytes, error))
        << error;
    EXPECT_TRUE(terms.empty());
    EXPECT_EQ(strings_bytes, 0u);
}

TEST(Dictionary, CommonPrefix) {
    const std::vector<std::string> terms = {"automata", "automate", "automatic", "automation"};
    std::vector<uint8_t> block;
    lab11::encode_terms_block(terms, 4, block);
    size_t raw_bytes = 0;
    for (const auto& term : terms) raw_bytes += term.size();
    EXPECT_LT(block.size(), raw_bytes);

    std::vector<uint8_t> encoded;
    std::string error;
    ASSERT_TRUE(lab11::encode_dictionary(terms, {1, 2, 3, 4}, {8, 16, 24, 32},
                                         {4, 4, 4, 4}, {100, 200, 300, 400}, 4, encoded,
                                         error))
        << error;
    std::vector<std::string> decoded;
    std::vector<uint32_t> df, doc_bytes, tf_bytes;
    std::vector<uint64_t> offsets;
    uint32_t block_size = 0;
    uint64_t strings_bytes = 0;
    ASSERT_TRUE(lab11::decode_dictionary(encoded.data(), encoded.size(), decoded, df, doc_bytes,
                                         tf_bytes, offsets, block_size, strings_bytes, error))
        << error;
    EXPECT_EQ(decoded, terms);
    EXPECT_EQ(df, (std::vector<uint32_t>{1, 2, 3, 4}));
    EXPECT_EQ(doc_bytes, (std::vector<uint32_t>{8, 16, 24, 32}));
    EXPECT_EQ(tf_bytes, (std::vector<uint32_t>{4, 4, 4, 4}));
    EXPECT_EQ(offsets, (std::vector<uint64_t>{100, 200, 300, 400}));
    EXPECT_EQ(block_size, 4u);
}

TEST(Dictionary, SingleTermAndLongTerm) {
    const std::string long_term(1000, 'x');
    const std::vector<std::string> terms = {long_term};
    for (const uint32_t block_size : {1u, 2u, 8u}) {
        std::vector<uint8_t> encoded;
        std::string error;
        ASSERT_TRUE(lab11::encode_dictionary(terms, {1}, {8}, {8}, {96}, block_size, encoded,
                                             error))
            << error;
        std::vector<std::string> decoded;
        std::vector<uint32_t> df, doc_bytes, tf_bytes;
        std::vector<uint64_t> offsets;
        uint32_t decoded_block = 0;
        uint64_t strings_bytes = 0;
        ASSERT_TRUE(lab11::decode_dictionary(encoded.data(), encoded.size(), decoded, df,
                                             doc_bytes, tf_bytes, offsets, decoded_block,
                                             strings_bytes, error))
            << error;
        EXPECT_EQ(decoded, terms);
        EXPECT_EQ(decoded_block, block_size);
    }
}

TEST(Dictionary, BlockSizesRoundTrip) {
    std::vector<std::string> terms;
    for (int i = 0; i < 37; ++i) {
        terms.push_back("prefix" + std::to_string(100 + i) + "suffix" + std::to_string(i));
    }
    for (const uint32_t block_size : {1u, 3u, 4u, 8u, 64u}) {
        std::vector<uint8_t> block;
        lab11::encode_terms_block(terms, block_size, block);
        std::vector<uint8_t> encoded;
        std::string error;
        std::vector<uint32_t> df(terms.size(), 1);
        std::vector<uint32_t> doc_bytes(terms.size(), 8);
        std::vector<uint32_t> tf_bytes(terms.size(), 8);
        std::vector<uint64_t> offsets(terms.size(), 100);
        ASSERT_TRUE(lab11::encode_dictionary(terms, df, doc_bytes, tf_bytes, offsets,
                                             block_size, encoded, error))
            << error;
        std::vector<std::string> decoded;
        std::vector<uint32_t> decoded_df, decoded_doc, decoded_tf;
        std::vector<uint64_t> decoded_offsets;
        uint32_t decoded_block = 0;
        uint64_t strings_bytes = 0;
        ASSERT_TRUE(lab11::decode_dictionary(encoded.data(), encoded.size(), decoded, decoded_df,
                                             decoded_doc, decoded_tf, decoded_offsets,
                                             decoded_block, strings_bytes, error))
            << error;
        EXPECT_EQ(decoded, terms);
        EXPECT_EQ(decoded_block, block_size);
    }
}

TEST(Dictionary, CorruptedHeaderFails) {
    const std::vector<std::string> terms = {"alpha", "beta"};
    std::vector<uint8_t> encoded;
    std::string error;
    ASSERT_TRUE(lab11::encode_dictionary(terms, {1, 1}, {8, 8}, {8, 8}, {100, 200}, 8, encoded,
                                         error));
    std::vector<uint8_t> bad = encoded;
    put_u32(bad, 0, 0xDEADBEEF);
    std::vector<std::string> decoded;
    std::vector<uint32_t> df, doc_bytes, tf_bytes;
    std::vector<uint64_t> offsets;
    uint32_t block_size = 0;
    uint64_t strings_bytes = 0;
    EXPECT_FALSE(lab11::decode_dictionary(bad.data(), bad.size(), decoded, df, doc_bytes,
                                          tf_bytes, offsets, block_size, strings_bytes, error));
}

TEST(Index, RejectsBadHeaderFields) {
    labv2::IndexV2 raw;
    std::string raw_path;
    std::string error;
    ASSERT_TRUE(build_tiny(raw, raw_path, error)) << error;
    const std::string compressed_path = temp_path("tiny_corrupt");
    lab11::CompressStats stats;
    ASSERT_TRUE(lab11::compress_index(raw_path, raw, Codec::Vb, compressed_path, stats, error))
        << error;
    const std::vector<uint8_t> original = read_bytes(compressed_path);
    ASSERT_GE(original.size(), 96u);

    auto expect_load_failure = [&](const std::vector<uint8_t>& bytes, const std::string& name) {
        const std::string path = temp_path("bad_" + name);
        write_bytes(path, bytes);
        lab11::CompressedIndex index;
        std::string load_error;
        EXPECT_FALSE(index.load(path, load_error)) << name;
        EXPECT_FALSE(load_error.empty()) << name;
        fs::remove(fs::u8path(path));
    };

    {
        std::vector<uint8_t> bad = original;
        put_u32(bad, 4, 3);
        expect_load_failure(bad, "version");
    }
    {
        std::vector<uint8_t> bad = original;
        put_u32(bad, 0, 0xDEADBEEF);
        expect_load_failure(bad, "magic");
    }
    {
        std::vector<uint8_t> bad = original;
        put_u32(bad, 12, 7u << 8);
        expect_load_failure(bad, "codec");
    }
    {
        std::vector<uint8_t> bad = original;
        bad.resize(bad.size() - 1);
        expect_load_failure(bad, "truncated");
    }
    {
        std::vector<uint8_t> bad = original;
        const uint64_t terms_offset = get_u64(bad, 64);
        ASSERT_LT(terms_offset + 4, bad.size());
        put_u32(bad, static_cast<size_t>(terms_offset), 0);
        expect_load_failure(bad, "dictionary");
    }

    fs::remove(fs::u8path(raw_path));
    fs::remove(fs::u8path(compressed_path));
}

TEST(Index, SectionsAddUp) {
    labv2::IndexV2 raw;
    std::string raw_path;
    std::string error;
    ASSERT_TRUE(build_tiny(raw, raw_path, error)) << error;
    const std::string compressed_path = temp_path("tiny_sections");
    lab11::CompressStats stats;
    ASSERT_TRUE(lab11::compress_index(raw_path, raw, Codec::Gamma, compressed_path, stats, error))
        << error;
    lab11::CompressedIndex compressed;
    ASSERT_TRUE(compressed.load(compressed_path, error)) << error;
    const auto sizes = compressed.sections();
    EXPECT_EQ(sizes.header, 96u);
    EXPECT_EQ(sizes.total, fs::file_size(fs::u8path(compressed_path)));
    EXPECT_EQ(sizes.header + sizes.documents + sizes.dictionary + sizes.postings, sizes.total);
    EXPECT_EQ(compressed.dictionary_table_bytes(),
              static_cast<uint64_t>(compressed.term_count()) * lab11::kDictionaryEntryBytes);
    fs::remove(fs::u8path(raw_path));
    fs::remove(fs::u8path(compressed_path));
}
