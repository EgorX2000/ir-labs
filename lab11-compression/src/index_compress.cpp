#include "index_compress.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

#include "dictionary_codec.h"

namespace lab11 {
namespace {

constexpr uint32_t kBlockSize = 8;

void put_u32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
}

void put_u64(std::vector<uint8_t>& out, uint64_t value) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFFu));
}

void put_f64(std::vector<uint8_t>& out, double value) {
    uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "unexpected double size");
    std::memcpy(&bits, &value, sizeof(bits));
    put_u64(out, bits);
}

double seconds_since(const std::chrono::steady_clock::time_point& start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace

bool compress_index(const std::string& source_path, const labv2::IndexV2& source, Codec codec,
                    const std::string& output_path, CompressStats& stats, std::string& error) {
    stats = {};
    stats.documents = source.doc_count();
    stats.terms = source.term_count();
    stats.postings = source.total_postings();
    error.clear();

    // Document section size is independent of the codec.
    for (uint32_t i = 0; i < source.doc_count(); ++i) {
        const labv2::DocInfo& doc = source.document(i);
        stats.documents_bytes += 4ull + doc.id.size() + 4ull + doc.title.size() + 4ull +
                                 doc.url.size() + 4ull + 8ull;
    }

    if (codec == Codec::None) {
        std::error_code copy_error;
        const std::filesystem::path from = std::filesystem::u8path(source_path);
        const std::filesystem::path to = std::filesystem::u8path(output_path);
        if (std::filesystem::equivalent(from, to, copy_error)) {
            // Nothing to do; the output already is the source file.
        } else {
            copy_error.clear();
            std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing,
                                       copy_error);
            if (copy_error) {
                error = "cannot copy index: " + copy_error.message();
                return false;
            }
        }
        uint64_t strings = 0;
        for (uint32_t id = 0; id < source.term_count(); ++id) strings += source.term_text(id).size();
        stats.term_strings_bytes = strings;
        stats.table_bytes = static_cast<uint64_t>(source.term_count()) * labv2::kDictionaryEntryBytes;
        stats.dictionary_bytes = strings + stats.table_bytes;
        stats.postings_bytes = source.total_postings() * 8ull;
        stats.total_bytes = source.file_bytes();
        stats.block_size = 0;
        return true;
    }

    try {
        const uint32_t term_count = source.term_count();
        std::vector<uint32_t> order(term_count);
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&source](uint32_t a, uint32_t b) {
            return source.term_text(a) < source.term_text(b);
        });

        std::vector<std::string> sorted_terms;
        sorted_terms.reserve(term_count);
        for (const uint32_t id : order) sorted_terms.push_back(source.term_text(id));

        const auto dictionary_start = std::chrono::steady_clock::now();
        std::vector<uint8_t> terms_block;
        encode_terms_block(sorted_terms, kBlockSize, terms_block);
        stats.term_strings_bytes = terms_block.size();
        stats.table_bytes = static_cast<uint64_t>(term_count) * kDictionaryEntryBytes;
        stats.dictionary_bytes = 16ull + terms_block.size() + stats.table_bytes;
        stats.block_size = kBlockSize;
        stats.dictionary_seconds = seconds_since(dictionary_start);

        const uint64_t docs_offset = labv2::kHeaderBytes;
        const uint64_t terms_offset = docs_offset + stats.documents_bytes;
        const uint64_t postings_offset = terms_offset + stats.dictionary_bytes;
        if (postings_offset < terms_offset) {
            error = "index sections overflow";
            return false;
        }

        std::vector<uint32_t> df(term_count);
        std::vector<uint32_t> doc_bytes(term_count);
        std::vector<uint32_t> tf_bytes(term_count);
        std::vector<uint64_t> offsets(term_count);
        std::vector<uint8_t> postings_blob;
        const uint64_t reserve_bytes =
            std::min<uint64_t>(source.total_postings() * 5ull, 300ull * 1024ull * 1024ull);
        postings_blob.reserve(static_cast<size_t>(reserve_bytes));

        const auto encode_start = std::chrono::steady_clock::now();
        std::vector<labv2::Posting> list;
        std::vector<uint32_t> deltas;
        std::vector<uint32_t> tfs;
        for (uint32_t i = 0; i < term_count; ++i) {
            const uint32_t id = order[i];
            df[i] = source.term_df(id);
            source.postings(id, list);
            if (list.size() != df[i]) {
                error = "posting list size mismatch while compressing";
                return false;
            }
            deltas.clear();
            tfs.clear();
            deltas.reserve(df[i]);
            tfs.reserve(df[i]);
            uint64_t previous = 0;
            for (size_t j = 0; j < list.size(); ++j) {
                const uint64_t delta = j == 0 ? list[j].doc : list[j].doc - previous;
                previous = list[j].doc;
                deltas.push_back(static_cast<uint32_t>(delta));
                tfs.push_back(list[j].tf);
            }
            const size_t before = postings_blob.size();
            if (!encode_values(codec, deltas.data(), deltas.size(), postings_blob, error)) {
                return false;
            }
            const size_t doc_written = postings_blob.size() - before;
            if (!encode_values(codec, tfs.data(), tfs.size(), postings_blob, error)) {
                return false;
            }
            const size_t tf_written = postings_blob.size() - before - doc_written;
            if (doc_written > std::numeric_limits<uint32_t>::max() ||
                tf_written > std::numeric_limits<uint32_t>::max()) {
                error = "compressed posting stream too large";
                return false;
            }
            offsets[i] = postings_offset + static_cast<uint64_t>(before);
            doc_bytes[i] = static_cast<uint32_t>(doc_written);
            tf_bytes[i] = static_cast<uint32_t>(tf_written);
        }
        stats.encode_seconds = seconds_since(encode_start);
        stats.postings_bytes = postings_blob.size();

        const auto write_start = std::chrono::steady_clock::now();
        const uint64_t file_bytes = postings_offset + postings_blob.size();
        const std::filesystem::path native = std::filesystem::u8path(output_path);
        std::ofstream out(native, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "cannot open output index";
            return false;
        }

        std::vector<uint8_t> header;
        header.reserve(labv2::kHeaderBytes);
        put_u32(header, labv2::kIndexMagic);
        put_u32(header, labv2::kIndexVersion);
        put_u32(header, labv2::kHeaderBytes);
        put_u32(header, flags_with_codec(source.flags() & labv2::kFlagStemming, codec));
        put_u32(header, source.doc_count());
        put_u32(header, term_count);
        put_u64(header, source.total_tokens());
        put_u64(header, source.total_postings());
        put_f64(header, source.average_document_length());
        put_u64(header, docs_offset);
        put_u64(header, terms_offset);
        put_u64(header, terms_offset);
        put_u64(header, postings_offset);
        put_u64(header, file_bytes);
        put_u64(header, 0);
        if (header.size() != labv2::kHeaderBytes) {
            error = "internal header size mismatch";
            return false;
        }
        out.write(reinterpret_cast<const char*>(header.data()),
                  static_cast<std::streamsize>(header.size()));

        for (uint32_t i = 0; i < source.doc_count(); ++i) {
            const labv2::DocInfo& doc = source.document(i);
            std::vector<uint8_t> chunk;
            chunk.reserve(12 + doc.id.size() + doc.title.size() + doc.url.size());
            put_u32(chunk, static_cast<uint32_t>(doc.id.size()));
            chunk.insert(chunk.end(), doc.id.begin(), doc.id.end());
            put_u32(chunk, static_cast<uint32_t>(doc.title.size()));
            chunk.insert(chunk.end(), doc.title.begin(), doc.title.end());
            put_u32(chunk, static_cast<uint32_t>(doc.url.size()));
            chunk.insert(chunk.end(), doc.url.begin(), doc.url.end());
            put_u32(chunk, doc.length);
            put_f64(chunk, doc.norm);
            out.write(reinterpret_cast<const char*>(chunk.data()),
                      static_cast<std::streamsize>(chunk.size()));
        }

        std::vector<uint8_t> dictionary;
        if (!encode_dictionary(sorted_terms, df, doc_bytes, tf_bytes, offsets, kBlockSize,
                               dictionary, error)) {
            return false;
        }
        if (dictionary.size() != stats.dictionary_bytes) {
            error = "dictionary size mismatch";
            return false;
        }
        out.write(reinterpret_cast<const char*>(dictionary.data()),
                  static_cast<std::streamsize>(dictionary.size()));
        if (!postings_blob.empty()) {
            out.write(reinterpret_cast<const char*>(postings_blob.data()),
                      static_cast<std::streamsize>(postings_blob.size()));
        }
        out.close();
        if (!out) {
            error = "cannot write output index";
            return false;
        }
        stats.total_bytes = file_bytes;
        stats.write_seconds = seconds_since(write_start);
        return true;
    } catch (const char* message) {
        error = message;
        return false;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    } catch (...) {
        error = "unexpected error while compressing";
        return false;
    }
}

}  // namespace lab11
