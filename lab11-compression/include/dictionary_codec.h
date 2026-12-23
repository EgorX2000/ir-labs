#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Prefix-compressed term dictionary for the lab 11 container.
//
// The terms are sorted lexicographically and split into blocks. Every block
// stores the longest common prefix of its first and last term once, then for
// each term only its suffix. A fixed table follows the term strings:
//   df u32, compressed doc-delta bytes u32, compressed tf bytes u32,
//   absolute posting offset u64.
// The postings of a term are two concatenated streams at that offset: all
// docID deltas, then all tf values, each encoded by the posting codec.
namespace lab11 {

inline constexpr uint32_t kDictionaryMagic = 0x31434944u;  // "DIC1" on disk
inline constexpr uint32_t kDictionaryEntryBytes = 20;

// Encodes only the prefix-compressed term strings (without the table).
void encode_terms_block(const std::vector<std::string>& sorted_terms, uint32_t block_size,
                        std::vector<uint8_t>& out);

bool encode_dictionary(const std::vector<std::string>& sorted_terms,
                       const std::vector<uint32_t>& df,
                       const std::vector<uint32_t>& doc_bytes,
                       const std::vector<uint32_t>& tf_bytes,
                       const std::vector<uint64_t>& postings_offsets, uint32_t block_size,
                       std::vector<uint8_t>& out, std::string& error);

bool decode_dictionary(const uint8_t* data, size_t size, std::vector<std::string>& terms,
                       std::vector<uint32_t>& df, std::vector<uint32_t>& doc_bytes,
                       std::vector<uint32_t>& tf_bytes,
                       std::vector<uint64_t>& postings_offsets, uint32_t& block_size,
                       uint64_t& term_strings_bytes, std::string& error);

}  // namespace lab11
