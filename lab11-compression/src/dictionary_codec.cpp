#include "dictionary_codec.h"

#include <algorithm>
#include <limits>

namespace lab11 {
namespace {

void put_u32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
}

void put_u64(std::vector<uint8_t>& out, uint64_t value) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFFu));
}

void put_varint(std::vector<uint8_t>& out, uint64_t value) {
    while (value >= 0x80u) {
        out.push_back(static_cast<uint8_t>((value & 0x7Fu) | 0x80u));
        value >>= 7;
    }
    out.push_back(static_cast<uint8_t>(value));
}

bool get_u32(const uint8_t* data, size_t size, size_t& pos, uint32_t& value) {
    if (size - pos < 4) return false;
    value = static_cast<uint32_t>(data[pos]) | (static_cast<uint32_t>(data[pos + 1]) << 8) |
            (static_cast<uint32_t>(data[pos + 2]) << 16) |
            (static_cast<uint32_t>(data[pos + 3]) << 24);
    pos += 4;
    return true;
}

bool get_u64(const uint8_t* data, size_t size, size_t& pos, uint64_t& value) {
    if (size - pos < 8) return false;
    value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<uint64_t>(data[pos + i]) << (8 * i);
    pos += 8;
    return true;
}

bool get_varint(const uint8_t* data, size_t size, size_t& pos, uint64_t& value) {
    value = 0;
    int shift = 0;
    for (;;) {
        if (pos >= size) return false;
        const uint8_t byte = data[pos++];
        if (shift >= 63 && (byte & 0x7Fu) != 0) return false;
        value |= static_cast<uint64_t>(byte & 0x7Fu) << shift;
        if ((byte & 0x80u) == 0) return true;
        shift += 7;
        if (shift > 63) return false;
    }
}

size_t common_prefix(const std::string& a, const std::string& b) {
    const size_t limit = std::min(a.size(), b.size());
    size_t i = 0;
    while (i < limit && a[i] == b[i]) ++i;
    return i;
}

}  // namespace

void encode_terms_block(const std::vector<std::string>& sorted_terms, uint32_t block_size,
                        std::vector<uint8_t>& out) {
    out.clear();
    if (sorted_terms.empty()) return;
    if (block_size == 0) block_size = 1;

    for (size_t start = 0; start < sorted_terms.size(); start += block_size) {
        const size_t count = std::min<size_t>(block_size, sorted_terms.size() - start);
        const size_t prefix_len =
            common_prefix(sorted_terms[start], sorted_terms[start + count - 1]);
        put_varint(out, static_cast<uint64_t>(prefix_len));
        out.insert(out.end(), sorted_terms[start].begin(),
                   sorted_terms[start].begin() + static_cast<std::ptrdiff_t>(prefix_len));
        put_varint(out, static_cast<uint64_t>(count));
        for (size_t i = 0; i < count; ++i) {
            const std::string& term = sorted_terms[start + i];
            const size_t suffix_len = term.size() - prefix_len;
            put_varint(out, static_cast<uint64_t>(suffix_len));
            out.insert(out.end(), term.begin() + static_cast<std::ptrdiff_t>(prefix_len),
                       term.end());
        }
    }
}

bool encode_dictionary(const std::vector<std::string>& sorted_terms,
                       const std::vector<uint32_t>& df,
                       const std::vector<uint32_t>& doc_bytes,
                       const std::vector<uint32_t>& tf_bytes,
                       const std::vector<uint64_t>& postings_offsets, uint32_t block_size,
                       std::vector<uint8_t>& out, std::string& error) {
    error.clear();
    const size_t count = sorted_terms.size();
    if (df.size() != count || doc_bytes.size() != count || tf_bytes.size() != count ||
        postings_offsets.size() != count) {
        error = "dictionary arrays have different sizes";
        return false;
    }
    if (count > std::numeric_limits<uint32_t>::max()) {
        error = "too many terms for the dictionary";
        return false;
    }

    std::vector<uint8_t> terms_block;
    encode_terms_block(sorted_terms, block_size, terms_block);
    if (terms_block.size() > std::numeric_limits<uint32_t>::max()) {
        error = "term strings section too large";
        return false;
    }

    out.clear();
    out.reserve(16 + terms_block.size() + count * kDictionaryEntryBytes);
    put_u32(out, kDictionaryMagic);
    put_u32(out, block_size);
    put_u32(out, static_cast<uint32_t>(count));
    put_u32(out, static_cast<uint32_t>(terms_block.size()));
    out.insert(out.end(), terms_block.begin(), terms_block.end());
    for (size_t i = 0; i < count; ++i) {
        put_u32(out, df[i]);
        put_u32(out, doc_bytes[i]);
        put_u32(out, tf_bytes[i]);
        put_u64(out, postings_offsets[i]);
    }
    return true;
}

bool decode_dictionary(const uint8_t* data, size_t size, std::vector<std::string>& terms,
                       std::vector<uint32_t>& df, std::vector<uint32_t>& doc_bytes,
                       std::vector<uint32_t>& tf_bytes,
                       std::vector<uint64_t>& postings_offsets, uint32_t& block_size,
                       uint64_t& term_strings_bytes, std::string& error) {
    terms.clear();
    df.clear();
    doc_bytes.clear();
    tf_bytes.clear();
    postings_offsets.clear();
    term_strings_bytes = 0;
    error.clear();

    if (size < 16) {
        error = "truncated dictionary header";
        return false;
    }
    size_t pos = 0;
    uint32_t magic = 0;
    uint32_t term_count = 0;
    uint32_t strings_bytes = 0;
    if (!get_u32(data, size, pos, magic) || magic != kDictionaryMagic) {
        error = "bad dictionary magic";
        return false;
    }
    if (!get_u32(data, size, pos, block_size) || block_size == 0) {
        error = "bad dictionary block size";
        return false;
    }
    if (!get_u32(data, size, pos, term_count)) {
        error = "truncated dictionary term count";
        return false;
    }
    if (!get_u32(data, size, pos, strings_bytes)) {
        error = "truncated dictionary strings size";
        return false;
    }

    const uint64_t strings_end = 16ull + strings_bytes;
    const uint64_t table_bytes = static_cast<uint64_t>(term_count) * kDictionaryEntryBytes;
    if (strings_end > size || table_bytes > size - strings_end ||
        strings_end + table_bytes != size) {
        error = "dictionary section size mismatch";
        return false;
    }

    terms.reserve(term_count);
    size_t strings_pos = 16;
    const size_t strings_limit = static_cast<size_t>(strings_end);
    while (terms.size() < term_count) {
        uint64_t prefix_len = 0;
        uint64_t count = 0;
        if (!get_varint(data, strings_limit, strings_pos, prefix_len)) {
            error = "truncated dictionary block prefix length";
            return false;
        }
        if (prefix_len > strings_limit - strings_pos) {
            error = "dictionary block prefix out of bounds";
            return false;
        }
        const std::string prefix(reinterpret_cast<const char*>(data + strings_pos),
                                 static_cast<size_t>(prefix_len));
        strings_pos += static_cast<size_t>(prefix_len);
        if (!get_varint(data, strings_limit, strings_pos, count) || count == 0) {
            error = "bad dictionary block term count";
            return false;
        }
        if (count > term_count - terms.size()) {
            error = "dictionary block exceeds term count";
            return false;
        }
        for (uint64_t i = 0; i < count; ++i) {
            uint64_t suffix_len = 0;
            if (!get_varint(data, strings_limit, strings_pos, suffix_len)) {
                error = "truncated dictionary term length";
                return false;
            }
            if (suffix_len > strings_limit - strings_pos) {
                error = "dictionary term out of bounds";
                return false;
            }
            std::string term = prefix;
            term.append(reinterpret_cast<const char*>(data + strings_pos),
                        static_cast<size_t>(suffix_len));
            strings_pos += static_cast<size_t>(suffix_len);
            if (term.size() > std::numeric_limits<uint32_t>::max()) {
                error = "dictionary term too long";
                return false;
            }
            terms.push_back(std::move(term));
        }
    }
    if (strings_pos != strings_limit) {
        error = "trailing bytes in dictionary strings";
        return false;
    }
    if (terms.size() != term_count) {
        error = "dictionary term count mismatch";
        return false;
    }

    df.reserve(term_count);
    doc_bytes.reserve(term_count);
    tf_bytes.reserve(term_count);
    postings_offsets.reserve(term_count);
    size_t table_pos = strings_limit;
    for (uint32_t i = 0; i < term_count; ++i) {
        uint32_t term_df = 0;
        uint32_t term_doc_bytes = 0;
        uint32_t term_tf_bytes = 0;
        uint64_t offset = 0;
        if (!get_u32(data, size, table_pos, term_df) ||
            !get_u32(data, size, table_pos, term_doc_bytes) ||
            !get_u32(data, size, table_pos, term_tf_bytes) ||
            !get_u64(data, size, table_pos, offset)) {
            error = "truncated dictionary table";
            return false;
        }
        df.push_back(term_df);
        doc_bytes.push_back(term_doc_bytes);
        tf_bytes.push_back(term_tf_bytes);
        postings_offsets.push_back(offset);
    }
    term_strings_bytes = strings_bytes;
    return true;
}

}  // namespace lab11
