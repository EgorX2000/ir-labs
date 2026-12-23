#include "tokenizer.h"

#include <cstdint>
#include <climits>
#include <cstdio>
#include <string>
#include <vector>

// Windows ICU C ABI, linked through MinGW libicu.a. These are the only
// imported Unicode operations. Scanning and normalization policy are ours.
extern "C" {
struct UNormalizer2;
const UNormalizer2* unorm2_getNFCInstance(int32_t*);
int32_t unorm2_normalize(const UNormalizer2*, const char16_t*, int32_t,
                         char16_t*, int32_t, int32_t*);
char16_t* u_strFromUTF8(char16_t*, int32_t, int32_t*, const char*, int32_t, int32_t*);
int32_t u_strToLower(char16_t*, int32_t, const char16_t*, int32_t, const char*, int32_t*);
int8_t u_charType(int32_t);
void u_getUnicodeVersion(uint8_t*);
}

namespace {

constexpr int32_t buffer_overflow = 15; // ICU U_BUFFER_OVERFLOW_ERROR

bool prepare_text(const char* text, size_t bytes, std::u16string& prepared) {
    if (!bytes) return true;
    std::u16string decoded(bytes, 0); // UTF-8 byte count bounds UTF-16 units
    int32_t status = 0, units = 0;
    u_strFromUTF8(decoded.data(), static_cast<int32_t>(bytes), &units,
                  text, static_cast<int32_t>(bytes), &status);
    if (status > 0) return false;

    status = 0;
    const auto* nfc = unorm2_getNFCInstance(&status);
    if (status > 0 || !nfc) return false;
    prepared.resize(units);
    int32_t size = unorm2_normalize(nfc, decoded.data(), units, prepared.data(), units, &status);
    if (status == buffer_overflow) {
        status = 0;
        prepared.resize(size);
        size = unorm2_normalize(nfc, decoded.data(), units, prepared.data(), size, &status);
    }
    if (status > 0) return false;
    prepared.resize(size);

    for (auto& ch : prepared) {
        switch (ch) {
        case u'‐': case u'‑': case u'﹣': case u'－': ch = u'-'; break;
        case u'’': case u'ʼ': ch = u'\''; break;
        default: break;
        }
    }
    return true;
}

struct Point { uint32_t value; size_t next; };

Point read_point(const char16_t* text, size_t size, size_t i) {
    if (i == size) return {0, size};
    const uint32_t head = text[i++];
    if (head >= 0xd800 && head <= 0xdbff && i < size)
        return {0x10000 + ((head - 0xd800) << 10) + (text[i] - 0xdc00), i + 1};
    return {head, i};
}

int category(uint32_t cp) {
    if (cp >= '0' && cp <= '9') return 9;
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
        (cp >= U'А' && cp <= U'я') || cp == U'Ё' || cp == U'ё') return 1;
    return cp < 128 ? 0 : u_charType(static_cast<int32_t>(cp));
}

bool word_char(uint32_t cp) {
    const int c = category(cp);
    return (c >= 1 && c <= 5) || (c >= 9 && c <= 11); // L* and Nd, Nl, No
}

void append_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 63)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (cp & 63)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 63)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (cp & 63)));
    }
}

bool normalize_token(const char16_t* text, size_t size, bool decimal,
                     std::u16string& lower, std::string& output, size_t& points) {
    output.clear();
    points = 0;
    bool simple = true;
    for (size_t i = 0; i < size; ++i) {
        const auto ch = text[i];
        if (ch >= 128 && !(ch >= u'А' && ch <= u'я') && ch != u'Ё' && ch != u'ё') {
            simple = false;
            break;
        }
    }

    if (!simple) {
        lower.resize(size);
        int32_t status = 0;
        int32_t n = u_strToLower(lower.data(), static_cast<int32_t>(size), text,
                                 static_cast<int32_t>(size), "", &status);
        if (status == buffer_overflow) {
            status = 0;
            lower.resize(n);
            n = u_strToLower(lower.data(), n, text, static_cast<int32_t>(size), "", &status);
        }
        if (status > 0) return false;
        text = lower.data();
        size = static_cast<size_t>(n);
    }

    for (size_t i = 0; i < size;) {
        auto [cp, next] = read_point(text, size, i);
        i = next;
        if (simple && cp >= 'A' && cp <= 'Z') cp += 'a' - 'A';
        if (simple && cp >= U'А' && cp <= U'Я') cp += U'а' - U'А';
        if (cp == U'Ё' || cp == U'ё') cp = U'е';
        if (decimal && cp == ',') cp = '.';
        append_utf8(output, cp);
        ++points;
    }
    return true;
}
}

bool iter_tokens(const char* text, size_t bytes, TokenSink sink, void* context) {
    if ((!text && bytes) || !sink || bytes >= INT32_MAX) return false;
    std::u16string prepared, lower;
    std::string token;
    if (!prepare_text(text, bytes, prepared)) return false;

    const char16_t* data = prepared.data();
    const size_t size = prepared.size();
    for (size_t start = 0; start < size;) {
        Point first = read_point(data, size, start);
        const int first_category = category(first.value);
        if (!((first_category >= 1 && first_category <= 5) ||
              (first_category >= 9 && first_category <= 11))) {
            start = first.next;
            continue;
        }

        size_t end = first.next;
        bool decimal = false;
        if (first_category == 9) {
            while (category(read_point(data, size, end).value) == 9)
                end = read_point(data, size, end).next;
            Point separator = read_point(data, size, end);
            if ((separator.value == '.' || separator.value == ',') &&
                category(read_point(data, size, separator.next).value) == 9) {
                decimal = true;
                end = separator.next;
                while (category(read_point(data, size, end).value) == 9)
                    end = read_point(data, size, end).next;
            }
        }

        if (!decimal) {
            for (;;) {
                const auto next = read_point(data, size, end);
                if (word_char(next.value)) end = next.next;
                else if ((next.value == '-' || next.value == '\'') &&
                         word_char(read_point(data, size, next.next).value))
                    end = read_point(data, size, next.next).next;
                else break;
            }
        }

        size_t points;
        if (!normalize_token(data + start, end - start, decimal, lower, token, points) ||
            !sink(context, token.data(), token.size(), points)) return false;
        start = end;
    }
    return true;
}

void unicode_version(char (&out)[16]) {
    uint8_t v[4];
    u_getUnicodeVersion(v);
    std::snprintf(out, sizeof(out), "%u.%u.%u", v[0] + 0u, v[1] + 0u, v[2] + 0u);
}

struct TokenBuffer::Storage {
    struct Entry { size_t offset, bytes, points; };
    std::string text;
    std::vector<Entry> tokens;
};

TokenBuffer::TokenBuffer() : storage_(new Storage) {}
TokenBuffer::~TokenBuffer() { delete storage_; }

bool TokenBuffer::tokenize(const char* text, size_t bytes) {
    clear();
    auto copy = [](void* data, const char* token, size_t length, size_t points) {
        auto& s = *static_cast<Storage*>(data);
        s.tokens.push_back({s.text.size(), length, points});
        s.text.append(token, length);
        return true;
    };
    if (iter_tokens(text, bytes, copy, storage_)) return true;
    clear();
    return false;
}

void TokenBuffer::clear() {
    storage_->tokens.clear();
    storage_->text.clear();
}

size_t TokenBuffer::size() const { return storage_->tokens.size(); }

Token TokenBuffer::at(size_t index) const {
    if (index >= size()) return {};
    const auto& t = storage_->tokens[index];
    return {storage_->text.data() + t.offset, t.bytes, t.points};
}
