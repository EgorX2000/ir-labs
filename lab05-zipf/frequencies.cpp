#include "frequencies.h"
#include "tokenizer.h"
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {
uint64_t hash_bytes(const char* text, size_t length) {
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; ++i) {
        hash ^= static_cast<unsigned char>(text[i]);
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

size_t locate(Term* slots, size_t capacity, uint64_t hash, const char* text, size_t length) {
    const size_t mask = capacity - 1;
    size_t slot = static_cast<size_t>(hash) & mask;
    while (slots[slot].text) {
        const Term& term = slots[slot];
        if (term.hash == hash && term.length == length && memcmp(term.text, text, length) == 0)
            break;
        slot = (slot + 1) & mask;
    }
    return slot;
}

template<class T, class Before>
void merge_sort(T* values, T* scratch, size_t first, size_t end, Before before) {
    if (end - first < 2) return;
    const size_t middle = first + (end - first) / 2;
    merge_sort(values, scratch, first, middle, before);
    merge_sort(values, scratch, middle, end, before);

    size_t left = first;
    size_t right = middle;
    for (size_t out = first; out < end; ++out) {
        if (left == middle || (right < end && before(values[right], values[left])))
            scratch[out] = values[right++];
        else
            scratch[out] = values[left++];
    }
    for (size_t i = first; i < end; ++i) values[i] = scratch[i];
}
}

TermTable::~TermTable() {
    for (size_t i = 0; i < capacity_; ++i) free(slots_[i].text);
    free(slots_);
}

bool TermTable::grow() {
    if (capacity_ > SIZE_MAX / sizeof(Term) / 2) return false;
    const size_t capacity = capacity_ ? capacity_ * 2 : 32;
    auto* slots = static_cast<Term*>(calloc(capacity, sizeof(Term)));
    if (!slots) return false;
    for (size_t i = 0; i < capacity_; ++i) {
        const Term& term = slots_[i];
        if (term.text)
            slots[locate(slots, capacity, term.hash, term.text, term.length)] = term;
    }
    free(slots_);
    slots_ = slots;
    capacity_ = capacity;
    return true;
}

bool TermTable::add(const char* text, size_t length) {
    if (!text || !length || length == SIZE_MAX || total_ == UINT64_MAX) return false;
    if (!capacity_ && !grow()) return false;
    const uint64_t hash = hash_bytes(text, length);
    size_t slot = locate(slots_, capacity_, hash, text, length);
    if (!slots_[slot].text) {
        if (size_ >= capacity_ - capacity_ / 4) {
            if (!grow()) return false;
            slot = locate(slots_, capacity_, hash, text, length);
        }
        auto* copy = static_cast<char*>(malloc(length + 1));
        if (!copy) return false;
        memcpy(copy, text, length);
        copy[length] = '\0';
        slots_[slot] = {copy, length, hash, 0};
        ++size_;
    }
    ++slots_[slot].count; // A single frequency cannot exceed the total.
    ++total_;
    return true;
}

const Term** TermTable::entries() const {
    if (!size_ || size_ > SIZE_MAX / sizeof(const Term*)) return nullptr;
    auto** values = static_cast<const Term**>(malloc(size_ * sizeof(const Term*)));
    if (!values) return nullptr;
    size_t j = 0;
    for (size_t i = 0; i < capacity_; ++i)
        if (slots_[i].text) values[j++] = &slots_[i];
    return values;
}

bool count_text(TermTable& table, const char* text, size_t length) {
    return iter_tokens(text, length, [](void* context, const char* token, size_t bytes, size_t) {
        return static_cast<TermTable*>(context)->add(token, bytes);
    }, &table);
}

const Term** rank_terms(const TermTable& table) {
    auto** values = table.entries();
    if (!values) return nullptr;
    auto** scratch = static_cast<const Term**>(malloc(table.size() * sizeof(const Term*)));
    if (!scratch) {
        free(values);
        return nullptr;
    }
    merge_sort(values, scratch, 0, table.size(), [](const Term* a, const Term* b) {
        if (a->count != b->count) return a->count > b->count;
        const size_t common = a->length < b->length ? a->length : b->length;
        const int cmp = memcmp(a->text, b->text, common); // unsigned byte order
        return cmp ? cmp < 0 : a->length < b->length;
    });
    free(scratch);
    return values;
}

double zipf_frequency(uint64_t k, size_t rank) {
    return static_cast<double>(k) / static_cast<double>(rank);
}

bool describe(const Term* const* ranked, size_t size, Description& result) {
    result = {};
    if (!ranked || !size || size > SIZE_MAX / sizeof(double) || !ranked[0]->count) return false;
    result.k = ranked[0]->count;
    for (size_t i = 0; i < size; ++i) {
        const auto count = ranked[i]->count;
        if (!count || result.tokens > UINT64_MAX - count) return false;
        result.tokens += count;
        if (count == 1) {
            if (!result.singletons) result.first_singleton_rank = i + 1;
            ++result.singletons;
        }
    }

    auto* ratios = static_cast<double*>(malloc(size * sizeof(double)));
    auto* scratch = static_cast<double*>(malloc(size * sizeof(double)));
    const bool allocated = ratios && scratch;
    if (allocated) {
        const double ranks = static_cast<double>(size);
        const size_t boundaries[] = {0, static_cast<size_t>(pow(ranks, 1.0 / 3.0)),
                                     static_cast<size_t>(pow(ranks, 2.0 / 3.0)), size};
        for (size_t b = 0; b < 3; ++b) {
            const size_t start = boundaries[b];
            const size_t end = boundaries[b + 1];
            if (start == end) continue;
            const size_t n = end - start;
            size_t close = 0;
            for (size_t i = 0; i < n; ++i) {
                const size_t rank = start + i + 1;
                const double ratio = static_cast<double>(ranked[rank - 1]->count)
                                     * static_cast<double>(rank) / static_cast<double>(result.k);
                ratios[i] = ratio;
                if (ratio >= 0.5 && ratio <= 2.0) ++close;
            }
            merge_sort(ratios, scratch, 0, n, [](double a, double b) { return a < b; });
            const double median = (ratios[(n - 1) / 2] + ratios[n / 2]) / 2.0;
            result.bands[result.band_count++] = {start + 1, end, median,
                                                  static_cast<double>(close) / static_cast<double>(n)};
        }
    }
    free(ratios);
    free(scratch);
    return allocated;
}

bool write_table(FILE* out, const Term* const* ranked, size_t size, uint64_t k) {
    if (fputs("rank,term,frequency,zipf_frequency\n", out) == EOF) return false;
    for (size_t i = 0; i < size; ++i) {
        const Term& term = *ranked[i];
        if (fprintf(out, "%zu,\"", i + 1) < 0) return false;
        for (size_t j = 0; j < term.length; ++j) {
            if (term.text[j] == '"' && fputc('"', out) == EOF) return false;
            if (fputc(static_cast<unsigned char>(term.text[j]), out) == EOF) return false;
        }
        if (fprintf(out, "\",%" PRIu64 ",%.17g\n", term.count, zipf_frequency(k, i + 1)) < 0)
            return false;
    }
    return true;
}
