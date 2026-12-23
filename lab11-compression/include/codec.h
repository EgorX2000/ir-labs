#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Integer codecs for lab 11. Values are unsigned 32-bit; every codec is
// lossless for the full uint32_t range, including 0 and UINT32_MAX.
namespace lab11 {

enum class Codec : uint32_t {
    None = 0,     // raw little-endian uint32 values
    Vb = 1,       // variable byte: 7 data bits + continuation bit
    Gamma = 2,    // Elias gamma over (value + 1), MSB-first bit stream
    Simple9 = 3,  // 4 control bits + 28 data bits, with a raw escape
};

inline constexpr uint32_t kCodecShift = 8;
inline constexpr uint32_t kCodecMask = 0xFF00u;

const char* codec_name(Codec codec);
bool parse_codec(const std::string& text, Codec& codec);
Codec codec_from_flags(uint32_t flags);
uint32_t flags_with_codec(uint32_t base_flags, Codec codec);

// Appends the encoded values to `out`; returns false only for an unknown codec.
bool encode_values(Codec codec, const uint32_t* values, size_t count,
                   std::vector<uint8_t>& out, std::string& error);

// Decodes exactly `count` values. `consumed` is the number of input bytes the
// decoder actually used (including the final byte padding for bit codecs).
// Truncated, overflowing or malformed input returns false and a message.
bool decode_values(Codec codec, const uint8_t* data, size_t size, size_t count,
                   std::vector<uint32_t>& out, size_t& consumed, std::string& error);

// Individual codecs, exposed for focused unit tests.
void vb_encode(const uint32_t* values, size_t count, std::vector<uint8_t>& out);
bool vb_decode(const uint8_t* data, size_t size, size_t count, std::vector<uint32_t>& out,
               size_t& consumed, std::string& error);

void gamma_encode(const uint32_t* values, size_t count, std::vector<uint8_t>& out);
bool gamma_decode(const uint8_t* data, size_t size, size_t count, std::vector<uint32_t>& out,
                  size_t& consumed, std::string& error);

void simple9_encode(const uint32_t* values, size_t count, std::vector<uint8_t>& out);
bool simple9_decode(const uint8_t* data, size_t size, size_t count, std::vector<uint32_t>& out,
                    size_t& consumed, std::string& error);

}  // namespace lab11
