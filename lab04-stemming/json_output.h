#pragma once

#include "json_format.h"

namespace lab {

struct JsonDocument {
    bson_t value = BSON_INITIALIZER;
    JsonDocument() = default;
    JsonDocument(const JsonDocument&) = delete;
    JsonDocument& operator=(const JsonDocument&) = delete;
    ~JsonDocument() { bson_destroy(&value); }
};

inline void require_json(bool ok) {
    if (!ok) throw "cannot build JSON output";
}

}
