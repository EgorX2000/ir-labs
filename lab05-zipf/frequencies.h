#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct Term {
    char* text;
    size_t length;
    uint64_t hash;
    uint64_t count;
};

// Owns the slot array and one UTF-8 copy per different term.
class TermTable {
public:
    TermTable() = default;
    TermTable(const TermTable&) = delete;
    TermTable& operator=(const TermTable&) = delete;
    ~TermTable();
    bool add(const char* text, size_t length);
    size_t size() const { return size_; }
    uint64_t total() const { return total_; }
    // Caller frees the returned array; entries are borrowed. Stop modifying
    // this table before ranking and keep it alive while using ranked views.
    const Term** entries() const;
private:
    bool grow();
    Term* slots_ = nullptr;
    size_t capacity_ = 0;
    size_t size_ = 0;
    uint64_t total_ = 0;
};

bool count_text(TermTable& table, const char* text, size_t length);
const Term** rank_terms(const TermTable& table);

struct Band {
    size_t first_rank;
    size_t last_rank;
    double median_ratio;
    double within_factor_two;
};
struct Description {
    uint64_t tokens;
    uint64_t k;
    size_t singletons;
    size_t first_singleton_rank;
    Band bands[3];
    size_t band_count;
};

double zipf_frequency(uint64_t k, size_t rank);
bool describe(const Term* const* ranked, size_t size, Description& result);
bool write_table(FILE* out, const Term* const* ranked, size_t size, uint64_t k);
