#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lab13 {

enum class QueryMode { Free, Boolean };

struct QueryTerm {
    std::string term;
    uint32_t tf = 1;
};

struct QueryNode {
    enum class Kind { Term, And, Or, Not };
    Kind kind = Kind::Term;
    std::string term;
    std::unique_ptr<QueryNode> left;
    std::unique_ptr<QueryNode> right;
};

struct ParsedQuery {
    QueryMode mode = QueryMode::Free;
    // Terms used for scoring: every token occurrence in Free mode, and only
    // terms outside NOT subtrees in Boolean mode.
    std::vector<QueryTerm> terms;
    std::unique_ptr<QueryNode> root;  // only for Boolean mode
};

// Free mode: whitespace-separated words combined with AND (like lab 8).
// Boolean mode is selected when the text contains !, &&, ||, ( or ).
// Implicit AND is supported.
bool parse_query(const std::string& text, ParsedQuery& out, std::string& error);

}  // namespace lab13
