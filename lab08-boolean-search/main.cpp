#include <chrono>
#include <iostream>

#include "search.h"
int main(int ac, char** av) {
    const char* path = nullptr;
    uint32_t limit = 10;
    uint32_t offset = 0;
    for (int i = 1; i < ac; i++) {
        if (std::string(av[i]) == "--index" && i + 1 < ac)
            path = av[++i];
        else if (std::string(av[i]) == "--limit" && i + 1 < ac)
            limit = (uint32_t)std::stoul(av[++i]);
        else if (std::string(av[i]) == "--offset" && i + 1 < ac)
            offset = (uint32_t)std::stoul(av[++i]);
        else {
            std::cerr << "usage: boolean-search --index INDEX [--limit N] "
                         "[--offset M]\n";
            return 2;
        }
    }
    if (!path) {
        std::cerr << "usage: boolean-search --index INDEX [--limit N] "
                     "[--offset M]\n";
        return 2;
    }
    SearchIndex x;
    std::string e;
    if (!x.load(path, e)) {
        std::cerr << e << '\n';
        return 1;
    }
    std::string q;
    while (std::getline(std::cin, q)) {
        e.clear();
        auto t = std::chrono::steady_clock::now();
        auto r = x.query(q, e);
        if (!e.empty()) {
            std::cout << "ERROR\t" << e << '\n';
            continue;
        }
        std::cout << "COUNT\t" << r.size() << "\tMS\t"
                  << std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - t)
                         .count()
                  << '\n';
        size_t start = offset < r.size() ? offset : r.size();
        size_t rem = r.size() - start;
        size_t n = limit < rem ? limit : rem;
        for (size_t j = start; j < start + n; j++) {
            auto i = r[j];
            std::cout << i << '\t' << x.document(i).title << '\t'
                      << x.document(i).url << '\n';
        }
    }
}