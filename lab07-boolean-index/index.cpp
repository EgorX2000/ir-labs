#include "index.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "corpus.h"
#include "tokenizer.h"

struct Term {
    char* text;
    uint32_t bytes, count, capacity, last_doc;
    uint32_t* docs;
};
struct Doc {
    char* title;
    char* url;
};
struct Index {
    Term* terms;
    uint32_t term_count, term_capacity;
    uint32_t* slots;
    uint32_t slot_count;
    Doc* docs;
    uint32_t doc_count, doc_capacity;
    uint64_t tokens, input_bytes;
};

static uint64_t hash_bytes(const char* s, size_t n) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < n; ++i) {
        h ^= (unsigned char)s[i];
        h *= 1099511628211ULL;
    }
    return h;
}
static void* grow(void* p, size_t n) {
    void* q = realloc(p, n);
    if (!q) throw "out of memory";
    return q;
}
static char* copy_text(const char* s) {
    size_t n = strlen(s) + 1;
    char* p = (char*)malloc(n);
    if (!p) throw "out of memory";
    memcpy(p, s, n);
    return p;
}
static void rehash(Index* x, uint32_t cap) {
    uint32_t* s = (uint32_t*)calloc(cap, sizeof(uint32_t));
    if (!s) throw "out of memory";
    for (uint32_t id = 1; id <= x->term_count; ++id) {
        size_t p =
            (size_t)hash_bytes(x->terms[id - 1].text, x->terms[id - 1].bytes) &
            (cap - 1);
        while (s[p]) p = (p + 1) & (cap - 1);
        s[p] = id;
    }
    free(x->slots);
    x->slots = s;
    x->slot_count = cap;
}
static uint32_t find_term(Index* x, const char* s, size_t n) {
    if (!x->slot_count) return 0;
    size_t p = (size_t)hash_bytes(s, n) & (x->slot_count - 1);
    for (;;) {
        uint32_t id = x->slots[p];
        if (!id) return 0;
        Term& t = x->terms[id - 1];
        if (t.bytes == n && !memcmp(t.text, s, n)) return id;
        p = (p + 1) & (x->slot_count - 1);
    }
}
static uint32_t intern(Index* x, const char* s, size_t n) {
    uint32_t id = find_term(x, s, n);
    if (id) return id;
    if (!x->slot_count || ((x->term_count + 1) * 4 >= x->slot_count * 3))
        rehash(x, x->slot_count ? x->slot_count * 2 : 64);
    x->terms = (Term*)grow(x->terms, (x->term_count + 1) * sizeof(Term));
    Term& t = x->terms[x->term_count++];
    t.text = (char*)malloc(n + 1);
    if (!t.text) throw "out of memory";
    memcpy(t.text, s, n);
    t.text[n] = 0;
    t.bytes = (uint32_t)n;
    t.count = t.capacity = 0;
    t.last_doc = UINT32_MAX;
    t.docs = nullptr;
    size_t p = (size_t)hash_bytes(s, n) & (x->slot_count - 1);
    while (x->slots[p]) p = (p + 1) & (x->slot_count - 1);
    x->slots[p] = x->term_count;
    return x->term_count;
}
struct TokenContext {
    Index* index;
    uint32_t doc;
};
static bool token_sink(void* p, const char* s, size_t n, size_t) {
    TokenContext& c = *(TokenContext*)p;
    Index* x = c.index;
    uint32_t id = intern(x, s, n);
    Term& t = x->terms[id - 1];
    if (t.last_doc != c.doc) {
        if (t.count == t.capacity) {
            t.capacity = t.capacity ? t.capacity * 2 : 8;
            t.docs = (uint32_t*)grow(t.docs, t.capacity * sizeof(uint32_t));
        }
        t.docs[t.count++] = c.doc;
        t.last_doc = c.doc;
    }
    ++x->tokens;
    return true;
}
Index* index_create() { return (Index*)calloc(1, sizeof(Index)); }
void index_destroy(Index* x) {
    if (!x) return;
    for (uint32_t i = 0; i < x->term_count; ++i) {
        free(x->terms[i].text);
        free(x->terms[i].docs);
    }
    for (uint32_t i = 0; i < x->doc_count; ++i) {
        free(x->docs[i].title);
        free(x->docs[i].url);
    }
    free(x->terms);
    free(x->slots);
    free(x->docs);
    free(x);
}
bool index_add_document(Index* x, const char* title, const char* url,
                        const char* text, size_t bytes, char (&error)[512]) {
    try {
        if (x->doc_count == UINT32_MAX) {
            snprintf(error, 512, "too many documents");
            return false;
        }
        if (x->doc_count == x->doc_capacity) {
            x->doc_capacity = x->doc_capacity ? x->doc_capacity * 2 : 1024;
            x->docs = (Doc*)grow(x->docs, x->doc_capacity * sizeof(Doc));
        }
        Doc& d = x->docs[x->doc_count];
        d.title = copy_text(title ? title : "");
        d.url = copy_text(url ? url : "");
        TokenContext c{x, x->doc_count};
        if (!iter_tokens(text, bytes, token_sink, &c)) {
            snprintf(error, 512, "invalid UTF-8 document");
            return false;
        }
        x->input_bytes += bytes;
        ++x->doc_count;
        return true;
    } catch (const char* e) {
        snprintf(error, 512, "%s", e);
        return false;
    }
}
static bool put(FILE* f, const void* p, size_t n) {
    return fwrite(p, 1, n, f) == n;
}
static bool put_str(FILE* f, const char* s) {
    uint32_t n = (uint32_t)strlen(s);
    return put(f, &n, 4) && put(f, s, n);
}
bool index_write(const Index* x, const char* path, char (&error)[512]) {
    FILE* f = fopen(path, "wb");
    if (!f) {
        snprintf(error, 512, "cannot open output index");
        return false;
    }
    uint32_t magic = 0x3149524d, version = 1, reserved = 0;
    bool ok = put(f, &magic, 4) && put(f, &version, 4) &&
              put(f, &reserved, 4) && put(f, &x->doc_count, 4) &&
              put(f, &x->term_count, 4);
    for (uint32_t i = 0; ok && i < x->doc_count; ++i)
        ok = put_str(f, x->docs[i].title) && put_str(f, x->docs[i].url);
    for (uint32_t i = 0; ok && i < x->term_count; ++i) {
        const Term& t = x->terms[i];
        ok = put_str(f, t.text) && put(f, &t.count, 4) &&
             put(f, t.docs, t.count * 4);
    }
    fclose(f);
    if (!ok) snprintf(error, 512, "cannot write output index");
    return ok;
}
uint64_t index_documents(const Index* x) { return x->doc_count; }
uint64_t index_tokens(const Index* x) { return x->tokens; }
uint64_t index_terms(const Index* x) { return x->term_count; }
uint64_t index_bytes(const Index* x) { return x->input_bytes; }
