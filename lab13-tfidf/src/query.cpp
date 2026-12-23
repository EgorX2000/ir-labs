#include "query.h"

#include <cctype>
#include <utility>

#include "tokenizer.h"

namespace lab13 {
namespace {

struct TokenList {
    std::vector<std::string> items;
};

bool token_sink(void* context, const char* text, size_t bytes, size_t) {
    static_cast<TokenList*>(context)->items.emplace_back(text, bytes);
    return true;
}

bool tokenize(const char* text, size_t bytes, TokenList& out, std::string& error) {
    if (!iter_tokens(text, bytes, token_sink, &out)) {
        error = "invalid UTF-8 in query";
        return false;
    }
    return true;
}

bool has_boolean_syntax(const std::string& text) {
    for (const char c : text) {
        if (c == '!' || c == '&' || c == '|' || c == '(' || c == ')') return true;
    }
    return false;
}

std::unique_ptr<QueryNode> term_node(const std::string& term) {
    auto node = std::make_unique<QueryNode>();
    node->kind = QueryNode::Kind::Term;
    node->term = term;
    return node;
}

std::unique_ptr<QueryNode> binary_node(QueryNode::Kind kind, std::unique_ptr<QueryNode> left,
                                       std::unique_ptr<QueryNode> right) {
    auto node = std::make_unique<QueryNode>();
    node->kind = kind;
    node->left = std::move(left);
    node->right = std::move(right);
    return node;
}

// Only positive terms contribute to TF-IDF scores. Terms below NOT are needed
// for the strict candidate set, but not for ranking.
void collect_positive_terms(const QueryNode& node, std::vector<QueryTerm>& terms) {
    switch (node.kind) {
        case QueryNode::Kind::Term:
            terms.push_back({node.term, 1});
            break;
        case QueryNode::Kind::Not:
            break;
        case QueryNode::Kind::And:
        case QueryNode::Kind::Or:
            if (node.left) collect_positive_terms(*node.left, terms);
            if (node.right) collect_positive_terms(*node.right, terms);
            break;
    }
}

class Parser {
public:
    Parser(const std::string& text, ParsedQuery& out, std::string& error)
        : text_(text), out_(out), error_(error) {}

    bool run() {
        skip_space();
        if (pos_ == text_.size()) {
            error_ = "empty query";
            return false;
        }
        auto root = parse_expression(1);
        if (root == nullptr) return false;
        skip_space();
        if (pos_ != text_.size()) {
            error_ = "unexpected input";
            return false;
        }
        out_.root = std::move(root);
        out_.mode = QueryMode::Boolean;
        collect_positive_terms(*out_.root, out_.terms);
        return true;
    }

private:
    void skip_space() {
        while (pos_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[pos_]))) ++pos_;
    }

    std::unique_ptr<QueryNode> parse_expression(int minimum_precedence) {
        auto left = parse_primary();
        if (left == nullptr) return nullptr;

        for (;;) {
            skip_space();
            if (pos_ >= text_.size() || text_[pos_] == ')') break;

            int precedence = 0;
            bool implicit = false;
            if (text_.compare(pos_, 2, "||") == 0) {
                precedence = 1;
            } else if (text_.compare(pos_, 2, "&&") == 0) {
                precedence = 2;
            } else if (text_[pos_] == '&' || text_[pos_] == '|') {
                error_ = "invalid boolean operator";
                return nullptr;
            } else {
                precedence = 2;
                implicit = true;
            }
            if (precedence < minimum_precedence) break;
            if (!implicit) pos_ += 2;

            auto right = parse_expression(precedence + 1);
            if (right == nullptr) return nullptr;
            left = binary_node(precedence == 1 ? QueryNode::Kind::Or : QueryNode::Kind::And,
                               std::move(left), std::move(right));
        }
        return left;
    }

    std::unique_ptr<QueryNode> parse_primary() {
        skip_space();
        if (pos_ >= text_.size()) {
            error_ = "expected term";
            return nullptr;
        }
        if (text_[pos_] == '!') {
            ++pos_;
            auto operand = parse_expression(3);
            if (operand == nullptr) return nullptr;
            auto node = std::make_unique<QueryNode>();
            node->kind = QueryNode::Kind::Not;
            node->left = std::move(operand);
            return node;
        }
        if (text_[pos_] == '(') {
            ++pos_;
            auto inner = parse_expression(1);
            if (inner == nullptr) return nullptr;
            skip_space();
            if (pos_ >= text_.size() || text_[pos_] != ')') {
                error_ = "missing )";
                return nullptr;
            }
            ++pos_;
            return inner;
        }

        const size_t start = pos_;
        while (pos_ < text_.size() && !std::isspace(static_cast<unsigned char>(text_[pos_])) &&
               text_[pos_] != '(' && text_[pos_] != ')' && text_[pos_] != '&' &&
               text_[pos_] != '|') {
            ++pos_;
        }
        if (start == pos_) {
            error_ = "expected term";
            return nullptr;
        }

        TokenList tokens;
        if (!tokenize(text_.data() + start, pos_ - start, tokens, error_)) return nullptr;
        if (tokens.items.empty()) {
            error_ = "expected term";
            return nullptr;
        }

        std::unique_ptr<QueryNode> node;
        for (const std::string& item : tokens.items) {
            if (!node)
                node = term_node(item);
            else
                node = binary_node(QueryNode::Kind::And, std::move(node), term_node(item));
        }
        return node;
    }

    const std::string& text_;
    ParsedQuery& out_;
    std::string& error_;
    size_t pos_ = 0;
};

}  // namespace

bool parse_query(const std::string& text, ParsedQuery& out, std::string& error) {
    out = ParsedQuery{};
    error.clear();

    if (has_boolean_syntax(text)) {
        Parser parser(text, out, error);
        return parser.run();
    }

    TokenList tokens;
    if (!tokenize(text.data(), text.size(), tokens, error)) return false;
    if (tokens.items.empty()) {
        error = "empty query";
        return false;
    }
    out.mode = QueryMode::Free;
    for (const std::string& item : tokens.items) out.terms.push_back({item, 1});
    return true;
}

}  // namespace lab13
