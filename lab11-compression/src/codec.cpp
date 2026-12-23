#include "codec.h"

#include <cstring>
#include <limits>

namespace lab11 {
namespace {

// ---------------------------------------------------------------- bit writer
class BitWriter {
public:
    explicit BitWriter(std::vector<uint8_t>& out) : out_(out) {}

    void put_bit(bool bit) {
        if (bits_ == 0) byte_ = 0;
        byte_ = static_cast<uint8_t>((byte_ << 1) | (bit ? 1u : 0u));
        if (++bits_ == 8) {
            out_.push_back(byte_);
            bits_ = 0;
            byte_ = 0;
        }
    }

    void put_bits(uint64_t value, int count) {
        for (int i = count - 1; i >= 0; --i) put_bit(((value >> i) & 1u) != 0);
    }

    void flush() {
        if (bits_ == 0) return;
        byte_ = static_cast<uint8_t>(byte_ << (8 - bits_));
        out_.push_back(byte_);
        bits_ = 0;
        byte_ = 0;
    }

private:
    std::vector<uint8_t>& out_;
    uint8_t byte_ = 0;
    int bits_ = 0;
};

class BitReader {
public:
    BitReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    bool get_bit(bool& bit) {
        if (byte_pos_ >= size_) return false;
        bit = ((data_[byte_pos_] >> (7 - bit_pos_)) & 1u) != 0;
        if (++bit_pos_ == 8) {
            bit_pos_ = 0;
            ++byte_pos_;
        }
        return true;
    }

    size_t bytes_consumed() const { return byte_pos_ + (bit_pos_ ? 1 : 0); }

private:
    const uint8_t* data_;
    size_t size_;
    size_t byte_pos_ = 0;
    int bit_pos_ = 0;
};

void put_u32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
}

bool get_u32(const uint8_t* data, size_t size, size_t& pos, uint32_t& value) {
    if (size - pos < 4) return false;
    value = static_cast<uint32_t>(data[pos]) | (static_cast<uint32_t>(data[pos + 1]) << 8) |
            (static_cast<uint32_t>(data[pos + 2]) << 16) |
            (static_cast<uint32_t>(data[pos + 3]) << 24);
    pos += 4;
    return true;
}

int bits_for(uint32_t value) {
    int bits = 0;
    while (value) {
        ++bits;
        value >>= 1;
    }
    return bits;
}

struct Simple9Layout {
    uint32_t count;
    uint32_t bits;
};

// Indexed by the 4-bit control value. The order is the classic Simple9 order.
constexpr Simple9Layout kSimple9[9] = {
    {1, 28}, {2, 14}, {3, 9}, {4, 7}, {5, 5}, {7, 4}, {9, 3}, {14, 2}, {28, 1},
};

constexpr uint32_t kSimple9Escape = 15;

}  // namespace

const char* codec_name(Codec codec) {
    switch (codec) {
        case Codec::None: return "none";
        case Codec::Vb: return "vb";
        case Codec::Gamma: return "gamma";
        case Codec::Simple9: return "simple9";
    }
    return "unknown";
}

bool parse_codec(const std::string& text, Codec& codec) {
    if (text == "none") {
        codec = Codec::None;
        return true;
    }
    if (text == "vb") {
        codec = Codec::Vb;
        return true;
    }
    if (text == "gamma") {
        codec = Codec::Gamma;
        return true;
    }
    if (text == "simple9") {
        codec = Codec::Simple9;
        return true;
    }
    return false;
}

Codec codec_from_flags(uint32_t flags) {
    return static_cast<Codec>((flags & kCodecMask) >> kCodecShift);
}

uint32_t flags_with_codec(uint32_t base_flags, Codec codec) {
    return (base_flags & ~kCodecMask) | ((static_cast<uint32_t>(codec) << kCodecShift) & kCodecMask);
}

// ------------------------------------------------------------------------ VB
void vb_encode(const uint32_t* values, size_t count, std::vector<uint8_t>& out) {
    for (size_t i = 0; i < count; ++i) {
        uint32_t value = values[i];
        for (;;) {
            uint8_t byte = static_cast<uint8_t>(value & 0x7Fu);
            value >>= 7;
            if (value) byte = static_cast<uint8_t>(byte | 0x80u);
            out.push_back(byte);
            if (!value) break;
        }
    }
}

bool vb_decode(const uint8_t* data, size_t size, size_t count, std::vector<uint32_t>& out,
               size_t& consumed, std::string& error) {
    size_t pos = 0;
    out.clear();
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        uint32_t value = 0;
        int shift = 0;
        for (;;) {
            if (pos >= size) {
                error = "truncated variable-byte value";
                return false;
            }
            const uint8_t byte = data[pos++];
            if (shift == 28 && (byte & 0x7Fu) > 0x0Fu) {
                error = "variable-byte value overflows uint32";
                return false;
            }
            value |= static_cast<uint32_t>(byte & 0x7Fu) << shift;
            if ((byte & 0x80u) == 0) break;
            shift += 7;
            if (shift > 28) {
                error = "variable-byte continuation too long";
                return false;
            }
        }
        out.push_back(value);
    }
    consumed = pos;
    return true;
}

// --------------------------------------------------------------------- gamma
void gamma_encode(const uint32_t* values, size_t count, std::vector<uint8_t>& out) {
    BitWriter writer(out);
    for (size_t i = 0; i < count; ++i) {
        uint64_t value = static_cast<uint64_t>(values[i]) + 1ull;
        int bits = 0;
        for (uint64_t copy = value; copy > 1; copy >>= 1) ++bits;
        for (int z = 0; z < bits; ++z) writer.put_bit(false);
        writer.put_bits(value, bits + 1);
    }
    writer.flush();
}

bool gamma_decode(const uint8_t* data, size_t size, size_t count, std::vector<uint32_t>& out,
                  size_t& consumed, std::string& error) {
    BitReader reader(data, size);
    out.clear();
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        int zeros = 0;
        bool bit = false;
        for (;;) {
            if (!reader.get_bit(bit)) {
                error = "truncated gamma value";
                return false;
            }
            if (bit) break;
            if (++zeros > 63) {
                error = "gamma value too long";
                return false;
            }
        }
        uint64_t value = 1ull << zeros;
        for (int j = 0; j < zeros; ++j) {
            if (!reader.get_bit(bit)) {
                error = "truncated gamma suffix";
                return false;
            }
            if (bit) value |= 1ull << (zeros - 1 - j);
        }
        if (value == 0 || value - 1 > std::numeric_limits<uint32_t>::max()) {
            error = "gamma value overflows uint32";
            return false;
        }
        out.push_back(static_cast<uint32_t>(value - 1));
    }
    consumed = reader.bytes_consumed();
    return true;
}

// ------------------------------------------------------------------ Simple9
void simple9_encode(const uint32_t* values, size_t count, std::vector<uint8_t>& out) {
    size_t pos = 0;
    while (pos < count) {
        const uint32_t remaining = static_cast<uint32_t>(count - pos);
        uint32_t max_value = 0;
        // The layout is chosen from a bounded window; a layout with more slots
        // than values left is still valid and simply carries fewer values.
        for (uint32_t i = 0; i < remaining && i < 28; ++i) {
            if (values[pos + i] > max_value) max_value = values[pos + i];
        }
        if (max_value >= (1u << 28)) {
            put_u32(out, kSimple9Escape << 28);
            put_u32(out, values[pos]);
            ++pos;
            continue;
        }
        const int need = max_value ? bits_for(max_value) : 1;  // zero fits 1 bit
        int layout = -1;
        for (int i = 8; i >= 0; --i) {
            if (static_cast<int>(kSimple9[i].bits) >= need) {
                layout = i;
                break;
            }
        }
        if (layout < 0) {
            // Unreachable for max_value < 2^28, kept as a defensive branch.
            put_u32(out, kSimple9Escape << 28);
            put_u32(out, values[pos]);
            ++pos;
            continue;
        }
        const uint32_t slots = kSimple9[layout].count;
        const uint32_t bits = kSimple9[layout].bits;
        const uint32_t take = remaining < slots ? remaining : slots;
        uint32_t packed = 0;
        for (uint32_t i = 0; i < take; ++i) {
            const uint32_t mask = (1u << bits) - 1u;
            packed |= (values[pos + i] & mask) << (i * bits);
        }
        put_u32(out, (static_cast<uint32_t>(layout) << 28) | (packed & 0x0FFFFFFFu));
        pos += take;
    }
}

bool simple9_decode(const uint8_t* data, size_t size, size_t count, std::vector<uint32_t>& out,
                    size_t& consumed, std::string& error) {
    size_t pos = 0;
    out.clear();
    out.reserve(count);
    while (out.size() < count) {
        uint32_t word = 0;
        if (!get_u32(data, size, pos, word)) {
            error = "truncated Simple9 word";
            return false;
        }
        const uint32_t control = word >> 28;
        if (control == kSimple9Escape) {
            uint32_t raw = 0;
            if (!get_u32(data, size, pos, raw)) {
                error = "truncated Simple9 escape value";
                return false;
            }
            out.push_back(raw);
            continue;
        }
        if (control > 8) {
            error = "invalid Simple9 control value";
            return false;
        }
        const uint32_t slots = kSimple9[control].count;
        const uint32_t bits = kSimple9[control].bits;
        const uint32_t data_bits = word & 0x0FFFFFFFu;
        const uint32_t take =
            static_cast<uint32_t>(count - out.size()) < slots
                ? static_cast<uint32_t>(count - out.size())
                : slots;
        const uint32_t mask = (1u << bits) - 1u;
        for (uint32_t i = 0; i < take; ++i) {
            out.push_back((data_bits >> (i * bits)) & mask);
        }
    }
    consumed = pos;
    return true;
}

// ---------------------------------------------------------------- dispatcher
bool encode_values(Codec codec, const uint32_t* values, size_t count,
                   std::vector<uint8_t>& out, std::string& error) {
    switch (codec) {
        case Codec::None:
            for (size_t i = 0; i < count; ++i) put_u32(out, values[i]);
            return true;
        case Codec::Vb:
            vb_encode(values, count, out);
            return true;
        case Codec::Gamma:
            gamma_encode(values, count, out);
            return true;
        case Codec::Simple9:
            simple9_encode(values, count, out);
            return true;
    }
    error = "unknown codec";
    return false;
}

bool decode_values(Codec codec, const uint8_t* data, size_t size, size_t count,
                   std::vector<uint32_t>& out, size_t& consumed, std::string& error) {
    switch (codec) {
        case Codec::None: {
            if (count > size / 4) {
                error = "truncated raw value array";
                return false;
            }
            out.clear();
            out.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                const size_t p = i * 4;
                out.push_back(static_cast<uint32_t>(data[p]) |
                              (static_cast<uint32_t>(data[p + 1]) << 8) |
                              (static_cast<uint32_t>(data[p + 2]) << 16) |
                              (static_cast<uint32_t>(data[p + 3]) << 24));
            }
            consumed = count * 4;
            return true;
        }
        case Codec::Vb: return vb_decode(data, size, count, out, consumed, error);
        case Codec::Gamma: return gamma_decode(data, size, count, out, consumed, error);
        case Codec::Simple9: return simple9_decode(data, size, count, out, consumed, error);
    }
    error = "unknown codec";
    return false;
}

}  // namespace lab11
