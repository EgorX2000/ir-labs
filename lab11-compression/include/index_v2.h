#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// Public contract for the version 2 index owned by lab 11. Lab 11 builds it and
// compresses it; lab 13 reads only the compressed containers. The byte layout is
// documented in FORMAT.md.
namespace labv2 {

inline constexpr uint32_t kIndexMagic = 0x3249524D;  // "MIR2" on disk
inline constexpr uint32_t kIndexVersion = 2;
inline constexpr uint32_t kHeaderBytes = 96;
inline constexpr uint32_t kFlagStemming = 1u;
inline constexpr uint32_t kDictionaryEntryBytes = 24;

struct Posting {
    uint32_t doc = 0;
    uint32_t tf = 0;
};

struct DocInfo {
    std::string id;
    std::string title;
    std::string url;
    uint32_t length = 0;
    double norm = 0.0;
};

struct TermInfo {
    std::string text;
    uint32_t df = 0;
    uint64_t postings_offset = 0;
};

struct IndexStats {
    uint32_t documents = 0;
    uint32_t terms = 0;
    uint64_t tokens = 0;
    uint64_t postings = 0;
    uint64_t input_bytes = 0;
    uint64_t file_bytes = 0;
    double average_document_length = 0.0;
};

struct DocumentInput {
    std::string id;
    std::string title;
    std::string url;
    std::string text;
};

class IndexV2 {
public:
    bool load(const std::string& path, std::string& error);

    uint32_t doc_count() const { return static_cast<uint32_t>(docs_.size()); }
    uint32_t term_count() const { return static_cast<uint32_t>(terms_.size()); }
    uint32_t flags() const { return flags_; }
    bool has_stemming() const { return (flags_ & kFlagStemming) != 0; }
    uint64_t total_tokens() const { return total_tokens_; }
    uint64_t total_postings() const { return total_postings_; }
    double average_document_length() const { return average_doc_length_; }
    uint64_t file_bytes() const { return bytes_.size(); }

    const DocInfo& document(uint32_t doc_id) const;
    bool find_term(const std::string& text, uint32_t& term_id) const;
    uint32_t term_df(uint32_t term_id) const;
    const std::string& term_text(uint32_t term_id) const;
    double idf(uint32_t term_id) const;

    // Raw v2 stores doc deltas and tf as fixed 32-bit words.
    uint32_t term_doc_bytes(uint32_t term_id) const { return 4u * term_df(term_id); }
    uint32_t term_tf_bytes(uint32_t term_id) const { return 4u * term_df(term_id); }

    // Decodes a posting list; entries are returned in ascending doc order.
    void postings(uint32_t term_id, std::vector<Posting>& out) const;

private:
    std::vector<uint8_t> bytes_;
    std::vector<DocInfo> docs_;
    std::vector<TermInfo> terms_;
    std::unordered_map<std::string, uint32_t> lookup_;
    uint32_t flags_ = 0;
    uint64_t total_tokens_ = 0;
    uint64_t total_postings_ = 0;
    double average_doc_length_ = 0.0;
};

// Builds an index from already-read documents (the indexer feeds MongoDB rows
// into it). flags = 0 means no stemming. On failure `error` is filled.
bool build_index(const std::vector<DocumentInput>& documents, const std::string& path,
                 uint32_t flags, IndexStats& stats, std::string& error);

}  // namespace labv2
