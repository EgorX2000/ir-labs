#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// Adapted copy of lab04-stemming/terms.h for lab 13. The hash table and stable
// IDs are unchanged; each entry additionally keeps df, the last document that
// touched it and the term frequency in that document. The byte arena owns every
// key once; pointers into it do not survive an insertion.
namespace lab {

inline void* resize_memory(void* p, size_t n) {
    void* fresh = realloc(p, n);
    if (!fresh) throw "not enough memory";
    return fresh;
}

class Terms {
public:
    struct Entry {
        uint32_t offset, bytes;
        uint32_t df;
        uint32_t last_doc;
        uint32_t tf;
    };

    Terms() = default;
    Terms(const Terms&) = delete;
    Terms& operator=(const Terms&) = delete;
    ~Terms() { free(slots_); free(entries_); free(bytes_); }

    uint32_t find(const char* text, size_t bytes) const {
        if (!slots_count_) return 0;
        return slots_[position(text, bytes)];
    }

    uint32_t intern(const char* text, size_t length) {
        if (length >= UINT32_MAX) throw "term too long";
        if (const uint32_t existing = find(text, length)) return existing;
        if (count_ >= UINT32_MAX / 4 || length + 1 > UINT32_MAX - used_) throw "table too large";
        if (!slots_count_ || (count_ + 1) * 4 >= slots_count_ * 3)
            rebuild(slots_count_ ? slots_count_ * 2 : 32);
        if (count_ + 1 >= entries_count_) {
            entries_count_ = entries_count_ ? entries_count_ * 2 : 32;
            entries_ = static_cast<Entry*>(resize_memory(entries_, entries_count_ * sizeof(Entry)));
        }
        const size_t needed = used_ + length + 1;
        if (needed > byte_capacity_) {
            size_t capacity = byte_capacity_ ? byte_capacity_ : 1024;
            while (capacity < needed) capacity *= 2;
            bytes_ = static_cast<char*>(resize_memory(bytes_, capacity));
            byte_capacity_ = capacity;
        }
        const auto id = static_cast<uint32_t>(++count_);
        entries_[id] = {static_cast<uint32_t>(used_), static_cast<uint32_t>(length), 0,
                        UINT32_MAX, 0};
        memcpy(bytes_ + used_, text, length);
        bytes_[used_ + length] = '\0';
        used_ = needed;
        slots_[position(text, length)] = id;
        return id;
    }

    const char* text(uint32_t id) const { return bytes_ + entries_[id].offset; }
    Entry& entry(uint32_t id) { return entries_[id]; }
    const Entry& entry(uint32_t id) const { return entries_[id]; }
    uint32_t count() const { return static_cast<uint32_t>(count_); }

private:
    size_t position(const char* text, size_t length) const {
        uint64_t hash = 14695981039346656037ULL;
        for (size_t j = 0; j < length; ++j) {
            hash ^= static_cast<unsigned char>(text[j]);
            hash *= 1099511628211ULL;
        }
        hash ^= hash >> 32;
        size_t i = static_cast<size_t>(hash) & (slots_count_ - 1);
        while (const uint32_t id = slots_[i]) {
            if (entry(id).bytes == length && memcmp(this->text(id), text, length) == 0) break;
            i = (i + 1) & (slots_count_ - 1);
        }
        return i;
    }

    void rebuild(size_t capacity) {
        auto* new_slots = static_cast<uint32_t*>(calloc(capacity, sizeof(uint32_t)));
        if (!new_slots) throw "not enough memory";
        free(slots_);
        slots_ = new_slots;
        slots_count_ = capacity;
        for (uint32_t id = 1; id <= count_; ++id)
            slots_[position(text(id), entry(id).bytes)] = id;
    }

    uint32_t* slots_ = nullptr;
    Entry* entries_ = nullptr;
    char* bytes_ = nullptr;
    size_t slots_count_ = 0, count_ = 0, entries_count_ = 0, used_ = 0, byte_capacity_ = 0;
};
}  // namespace lab
