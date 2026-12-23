#pragma once
#include <stddef.h>

// text is UTF-8. A token pointer is valid only until its callback returns.
// Returning false from the sink stops iteration. Invalid UTF-8 returns false
// without a callback. The caller owns the input and any copied token.
using TokenSink = bool (*)(void*, const char*, size_t, size_t code_points);
bool iter_tokens(const char* text, size_t bytes, TokenSink sink, void* context);
struct Token { const char* data; size_t bytes; size_t code_points; };

// Optional result buffer for consumers that time tokenization separately.
// Views are valid until clear(), tokenize(), or destruction. Not thread-safe.
class TokenBuffer {
public:
    TokenBuffer();
    ~TokenBuffer();
    TokenBuffer(const TokenBuffer&) = delete;
    TokenBuffer& operator=(const TokenBuffer&) = delete;
    bool tokenize(const char* text, size_t bytes);
    void clear();
    size_t size() const;
    Token at(size_t index) const;  // empty view for an invalid index
private:
    struct Storage;
    Storage* storage_;
};

void unicode_version(char (&out)[16]);
inline constexpr char token_rules[] = "1.0";
