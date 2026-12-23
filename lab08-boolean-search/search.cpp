#include "search.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <fstream>
#include <utility>

#include "tokenizer.h"

static uint64_t H(const std::string& x) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : x) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

static bool u(std::ifstream& f, uint32_t& x) {
    f.read((char*)&x, 4);
    return (bool)f;
}

static bool s(std::ifstream& f, std::string& x) {
    uint32_t n;
    if (!u(f, n) || n > 100000000) return false;
    x.resize(n);
    f.read(x.data(), n);
    return (bool)f;
}

static std::vector<uint32_t> I(const std::vector<uint32_t>& a,
                               const std::vector<uint32_t>& b) {
    std::vector<uint32_t> r;
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) {
            r.push_back(a[i++]);
            j++;
        } else if (a[i] < b[j]) {
            i++;
        } else {
            j++;
        }
    }
    return r;
}

static std::vector<uint32_t> U(const std::vector<uint32_t>& a,
                               const std::vector<uint32_t>& b) {
    std::vector<uint32_t> r;
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        if (j == b.size() || (i < a.size() && a[i] < b[j])) {
            r.push_back(a[i++]);
        } else if (i == a.size() || b[j] < a[i]) {
            r.push_back(b[j++]);
        } else {
            r.push_back(a[i++]);
            j++;
        }
    }
    return r;
}

struct QueryTokens {
    std::vector<std::string> items;
};

static bool query_token_sink(void* p, const char* s, size_t n, size_t) {
    ((QueryTokens*)p)->items.emplace_back(s, n);
    return true;
}

SearchIndex::~SearchIndex() { delete[] table; }

const PostingSlot* SearchIndex::find(const std::string& key) const {
    if (!table_size) return nullptr;
    uint32_t i = (uint32_t)(H(key) & (table_size - 1));
    for (uint32_t n = 0; n < table_size; n++, i = (i + 1) & (table_size - 1)) {
        const auto& x = table[i];
        if (!x.used) return nullptr;
        if (x.term == key) return &x;
    }
    return nullptr;
}

bool SearchIndex::load(const std::string& path, std::string& e) {
    std::ifstream f(path, std::ios::binary);
    uint32_t m, v, z, n, t;
    if (!f || !u(f, m) || !u(f, v) || !u(f, z) || !u(f, n) || !u(f, t) ||
        m != 0x3149524d || v != 1) {
        e = "invalid index";
        return false;
    }
    docs.resize(n);
    table_size = 1;
    while (table_size < t * 2 + 1) table_size *= 2;
    table = new PostingSlot[table_size];
    for (auto& d : docs) {
        if (!s(f, d.title) || !s(f, d.url)) {
            e = "truncated documents";
            return false;
        }
    }
    for (uint32_t i = 0; i < t; i++) {
        std::string k;
        uint32_t c;
        if (!s(f, k) || !u(f, c)) {
            e = "truncated postings";
            return false;
        }
        uint32_t j = (uint32_t)(H(k) & (table_size - 1));
        while (table[j].used) j = (j + 1) & (table_size - 1);
        table[j].used = true;
        table[j].term = k;
        table[j].docs.resize(c);
        for (auto& x : table[j].docs) {
            if (!u(f, x) || x >= n) {
                e = "invalid posting";
                return false;
            }
        }
    }
    return true;
}

std::vector<uint32_t> SearchIndex::all() const {
    std::vector<uint32_t> r(docs.size());
    for (uint32_t i = 0; i < r.size(); i++) r[i] = i;
    return r;
}

std::vector<uint32_t> SearchIndex::parse(const std::string& x, size_t& k,
                                         int min, std::string& e) const {
    while (k < x.size() && isspace((unsigned char)x[k])) k++;
    if (k == x.size()) {
        e = "expected term";
        return {};
    }

    std::vector<uint32_t> a;
    if (x[k] == '!') {
        k++;
        auto b = parse(x, k, 3, e);
        if (!e.empty()) return {};
        auto allv = all();
        std::vector<uint32_t> r;
        size_t i = 0, j = 0;
        while (i < allv.size()) {
            if (j < b.size() && allv[i] == b[j]) {
                i++;
                j++;
            } else {
                r.push_back(allv[i++]);
            }
        }
        a = std::move(r);
    } else if (x[k] == '(') {
        k++;
        a = parse(x, k, 1, e);
        if (!e.empty()) return {};
        while (k < x.size() && isspace((unsigned char)x[k])) k++;
        if (k == x.size() || x[k++] != ')') {
            e = "missing )";
            return {};
        }
    } else {
        size_t b = k;
        while (k < x.size() && !isspace((unsigned char)x[k]) && x[k] != '(' &&
               x[k] != ')' && x[k] != '&' && x[k] != '|') {
            k++;
        }
        if (b == k) {
            e = "invalid token";
            return {};
        }

        QueryTokens qt;
        if (!iter_tokens(x.data() + b, k - b, query_token_sink, &qt)) {
            e = "invalid UTF-8";
            return {};
        }
        if (!qt.items.empty()) {
            const PostingSlot* it = find(qt.items[0]);
            if (it) {
                a = it->docs;
                for (size_t i = 1; i < qt.items.size() && !a.empty(); ++i) {
                    const PostingSlot* next = find(qt.items[i]);
                    if (!next) {
                        a.clear();
                        break;
                    }
                    a = I(a, next->docs);
                }
            }
        }
    }

    while (true) {
        size_t q = k;
        while (q < x.size() && isspace((unsigned char)x[q])) q++;
        bool imp =
            q > k && q < x.size() && x[q] != ')' && x[q] != '&' && x[q] != '|';
        if (q == x.size() || x[q] == ')') {
            k = q;
            break;
        }

        int op;
        if (x.compare(q, 2, "||") == 0)
            op = 1;
        else if (x.compare(q, 2, "&&") == 0)
            op = 2;
        else if (imp)
            op = 2;
        else {
            k = q;
            e = "expected operator";
            return {};
        }

        if (op < min) break;
        k = imp ? q : q + 2;
        auto b = parse(x, k, op + 1, e);
        if (!e.empty()) return {};
        a = (op == 1) ? U(a, b) : I(a, b);
    }

    return a;
}

std::vector<uint32_t> SearchIndex::query(const std::string& x,
                                         std::string& e) const {
    size_t k = 0;
    auto r = parse(x, k, 1, e);
    while (k < x.size() && isspace((unsigned char)x[k])) k++;
    if (e.empty() && k != x.size()) e = "unexpected input";
    return e.empty() ? r : std::vector<uint32_t>();
}