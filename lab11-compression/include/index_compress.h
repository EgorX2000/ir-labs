#pragma once
#include <cstdint>
#include <string>

#include "codec.h"
#include "index_v2.h"

namespace lab11 {

struct CompressStats {
    uint32_t documents = 0;
    uint32_t terms = 0;
    uint32_t block_size = 0;
    uint64_t postings = 0;
    uint64_t documents_bytes = 0;
    uint64_t term_strings_bytes = 0;
    uint64_t table_bytes = 0;
    uint64_t dictionary_bytes = 0;
    uint64_t postings_bytes = 0;
    uint64_t total_bytes = 0;
    double encode_seconds = 0.0;
    double dictionary_seconds = 0.0;
    double write_seconds = 0.0;
};

// Re-encodes an already loaded v2 index with the requested posting codec.
// Codec::None creates a byte-for-byte copy of the source file.
bool compress_index(const std::string& source_path, const labv2::IndexV2& source, Codec codec,
                    const std::string& output_path, CompressStats& stats, std::string& error);

}  // namespace lab11
