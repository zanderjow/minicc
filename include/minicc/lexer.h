#ifndef MINICC_LEXER_H
#define MINICC_LEXER_H

#include <cstddef>
#include <string_view>
#include <vector>

#include "minicc/diagnostic.h"
#include "minicc/token.h"

namespace minicc {

struct LexResult {
    std::vector<Token> tokens;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept { return diagnostics.empty(); }
};

class Lexer {
public:
    explicit Lexer(std::string_view source) noexcept;

    [[nodiscard]] LexResult tokenize();

private:
    [[nodiscard]] bool is_at_end() const noexcept;
    [[nodiscard]] char peek() const noexcept;
    [[nodiscard]] char peek_next() const noexcept;
    char advance() noexcept;

    void skip_whitespace() noexcept;
    void scan_token(LexResult& result);
    void scan_identifier_or_keyword(LexResult& result);
    void scan_number(LexResult& result);
    void scan_hex_integer(std::size_t start, int token_line, int token_column,
                          LexResult& result);
    void scan_float_tail(std::size_t start, int token_line, int token_column,
                         LexResult& result);
    void scan_leading_dot_float(LexResult& result);
    [[nodiscard]] bool consume_exponent(int token_line, int token_column,
                                        LexResult& result);
    void scan_slash_or_comment(LexResult& result);
    void scan_string_literal(LexResult& result);
    void scan_arithmetic_operator(LexResult& result);
    void scan_logical_operator(char expected, TokenType type, LexResult& result);
    void scan_relational_or_assign(LexResult& result);
    void scan_delimiter(LexResult& result);

    std::string_view source_;
    std::size_t pos_{0};
    int line_{1};
    int column_{1};
};

}  // namespace minicc

#endif  // MINICC_LEXER_H
