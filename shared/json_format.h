#pragma once

#include <bson/bson.h>
#include <stdio.h>

inline bool json_newline(FILE* out, size_t depth) {
    if (fputc('\n', out) == EOF) return false;
    for (size_t i = 0; i < depth; ++i)
        if (fputs("  ", out) == EOF) return false;
    return true;
}

// The input is JSON produced by libbson. Add whitespace only outside strings.
inline bool indent_json(FILE* out, const char* json, size_t length) {
    size_t depth = 0;
    bool quoted = false, escaped = false;
    char previous = '\0';
    for (size_t i = 0; i < length; ++i) {
        const char ch = json[i];
        if (quoted) {
            if (fputc(ch, out) == EOF) return false;
            if (escaped) escaped = false;
            else if (ch == '\\') escaped = true;
            else if (ch == '"') quoted = false;
            continue;
        }
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') continue;
        const bool after_open = previous == '{' || previous == '[';
        if (ch == '}' || ch == ']') {
            --depth;
            if (!after_open && !json_newline(out, depth)) return false;
        } else if ((after_open || previous == ',') && !json_newline(out, depth)) {
            return false;
        }
        if (fputc(ch, out) == EOF || (ch == ':' && fputc(' ', out) == EOF)) return false;
        if (ch == '{' || ch == '[') ++depth;
        if (ch == '"') quoted = true;
        previous = ch;
    }
    return true;
}

enum class JsonFormat { compact, pretty, array_line };

inline bool write_bson_json(FILE* out, const bson_t& value, JsonFormat format) {
    size_t length = 0;
    char* json = format == JsonFormat::array_line
        ? bson_array_as_relaxed_extended_json(&value, &length)
        : bson_as_relaxed_extended_json(&value, &length);
    if (!json) return false;
    const bool written = format == JsonFormat::pretty
        ? indent_json(out, json, length)
        : fwrite(json, 1, length, out) == length;
    bson_free(json);
    return written && fputc('\n', out) != EOF;
}
