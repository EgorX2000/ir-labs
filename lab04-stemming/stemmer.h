#pragma once
#include <stddef.h>

namespace lab {
// Input is a normalized mai_tokenizer token (including ё -> е).
// Result is a prefix length in bytes, at a complete UTF-8 boundary.
size_t stem_token(const char* text, size_t bytes);
}
