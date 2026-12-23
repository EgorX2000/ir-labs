#include <stdint.h>
#include <stdio.h>
#include <string.h>
static bool read_bytes(FILE* f, void* p, size_t n) {
    return fread(p, 1, n, f) == n;
}
static bool skip_string(FILE* f) {
    uint32_t n;
    if (!read_bytes(f, &n, 4)) return false;
    return fseek(f, (long)n, SEEK_CUR) == 0;
}
int main(int argc, char** argv) {
    if (argc != 3 || strcmp(argv[1], "--index")) {
        puts("verify-index --index INDEX");
        return 2;
    }
    FILE* f = fopen(argv[2], "rb");
    if (!f) {
        puts("cannot open index");
        return 1;
    }
    uint32_t magic = 0, version = 0, reserved = 0, documents = 0, terms = 0;
    bool ok = read_bytes(f, &magic, 4) && read_bytes(f, &version, 4) &&
              read_bytes(f, &reserved, 4) && read_bytes(f, &documents, 4) &&
              read_bytes(f, &terms, 4) && magic == 0x3149524d && version == 1;
    uint64_t postings = 0;
    bool sorted = true;
    if (ok)
        for (uint32_t i = 0; i < documents; ++i)
            ok = skip_string(f) && skip_string(f);
    if (ok)
        for (uint32_t i = 0; i < terms; ++i) {
            uint32_t n = 0, count = 0, previous = 0;
            if (!(read_bytes(f, &n, 4) && fseek(f, (long)n, SEEK_CUR) == 0 &&
                  read_bytes(f, &count, 4))) {
                ok = false;
                break;
            }
            for (uint32_t j = 0; j < count; ++j) {
                uint32_t doc = 0;
                if (!read_bytes(f, &doc, 4)) {
                    ok = false;
                    break;
                }
                if (doc >= documents || (j && doc <= previous)) sorted = false;
                previous = doc;
            }
            postings += count;
        }
    fseek(f, 0, SEEK_END);
    long end = ftell(f);
    fclose(f);
    FILE* out = fopen("index_verification.json", "wb");
    if (out) {
        fprintf(out,
                "{\n  \"valid\": %s,\n  \"format_version\": %u,\n  "
                "\"documents\": %u,\n  \"terms\": %u,\n  \"postings\": %llu,\n "
                " \"postings_sorted\": %s,\n  \"file_bytes\": %ld\n}\n",
                ok ? "true" : "false", version, documents, terms,
                (unsigned long long)postings, sorted ? "true" : "false", end);
        fclose(out);
    }
    printf("valid=%s documents=%u terms=%u postings=%llu sorted=%s bytes=%ld\n",
           ok ? "true" : "false", documents, terms,
           (unsigned long long)postings, sorted ? "true" : "false", end);
    return ok && sorted ? 0 : 1;
}
