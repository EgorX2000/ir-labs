#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "codec.h"
#include "index_v2.h"
#include "terms.h"

// Reader for the compressed containers built by lab 11. The container keeps the
// 96-byte v2 header, stores the codec in flags bits 8..15, and replaces the raw
// 8-byte postings with a codec-specific stream. Lab 13 searches through it.
namespace lab11 {

class CompressedIndex {
public:
    struct SectionSizes {
        uint64_t header = 0;
        uint64_t documents = 0;
        uint64_t dictionary = 0;
        uint64_t postings = 0;
        uint64_t total = 0;
    };

    bool load(const std::string& path, std::string& error);

    Codec codec() const { return codec_; }
    uint32_t flags() const { return flags_; }
    bool has_stemming() const { return (flags_ & labv2::kFlagStemming) != 0; }
    uint32_t doc_count() const { return static_cast<uint32_t>(docs_.size()); }
    uint32_t term_count() const { return static_cast<uint32_t>(terms_.size()); }
    uint64_t total_tokens() const { return total_tokens_; }
    uint64_t total_postings() const { return total_postings_; }
    double average_document_length() const { return average_doc_length_; }
    uint64_t file_bytes() const { return bytes_.size(); }

    uint32_t dictionary_block_size() const { return dictionary_block_size_; }
    uint64_t dictionary_strings_bytes() const { return dictionary_strings_bytes_; }
    uint64_t dictionary_table_bytes() const { return dictionary_table_bytes_; }
    uint32_t posting_bytes(uint32_t term_id) const;
    uint32_t term_doc_bytes(uint32_t term_id) const;
    uint32_t term_tf_bytes(uint32_t term_id) const;
    SectionSizes sections() const;

    const labv2::DocInfo& document(uint32_t doc_id) const;
    bool find_term(const std::string& text, uint32_t& term_id) const;
    uint32_t term_df(uint32_t term_id) const;
    const std::string& term_text(uint32_t term_id) const;
    double idf(uint32_t term_id) const;

    // Throws on a corrupted posting block; search code catches it at the top.
    void postings(uint32_t term_id, std::vector<labv2::Posting>& out) const;
    bool postings(uint32_t term_id, std::vector<labv2::Posting>& out, std::string& error) const;

private:
    std::vector<uint8_t> bytes_;
    std::vector<labv2::DocInfo> docs_;
    std::vector<labv2::TermInfo> terms_;
    std::vector<uint32_t> term_doc_bytes_;
    std::vector<uint32_t> term_tf_bytes_;
    std::unique_ptr<lab::Terms> lookup_;
    Codec codec_ = Codec::None;
    uint32_t flags_ = 0;
    uint32_t header_bytes_ = 0;
    uint32_t dictionary_block_size_ = 0;
    uint64_t total_tokens_ = 0;
    uint64_t total_postings_ = 0;
    double average_doc_length_ = 0.0;
    uint64_t docs_offset_ = 0;
    uint64_t term_arena_offset_ = 0;
    uint64_t terms_offset_ = 0;
    uint64_t postings_offset_ = 0;
    uint64_t dictionary_strings_bytes_ = 0;
    uint64_t dictionary_table_bytes_ = 0;
};

}  // namespace lab11
