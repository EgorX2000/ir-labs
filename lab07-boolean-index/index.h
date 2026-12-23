#pragma once
#include <stdint.h>
#include <stddef.h>

struct Index;
Index* index_create();
void index_destroy(Index* index);
bool index_add_document(Index* index, const char* title, const char* url,
                        const char* text, size_t bytes, char (&error)[512]);
bool index_write(const Index* index, const char* path, char (&error)[512]);
uint64_t index_documents(const Index* index);
uint64_t index_tokens(const Index* index);
uint64_t index_terms(const Index* index);
uint64_t index_bytes(const Index* index);
