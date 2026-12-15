#include "minicc/lexer.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>

#include "minicc/diagnostic.h"
#include "minicc/token.h"

namespace minicc {

namespace {

[[nodiscard]] constexpr bool is_ascii_digit(char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

[[nodiscard]] constexpr bool is_ascii_octal_digit(char ch) noexcept {
    return ch >= '0' && ch <= '7';
}

[[nodiscard]] constexpr bool is_ascii_hex_digit(char ch) noexcept {
    return is_ascii_digit(ch) || (ch >= 'a' && ch <= 'f') ||
           (ch >= 'A' && ch <= 'F');
}

[[nodiscard]] constexpr bool is_ascii_alpha(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

[[nodiscard]] constexpr bool is_identifier_start(char ch) noexcept {
    return is_ascii_alpha(ch) || ch == '_';
}

[[nodiscard]] constexpr bool is_identifier_part(char ch) noexcept {
    return is_identifier_start(ch) || is_ascii_digit(ch);
}

[[nodiscard]] std::optional<std::int64_t> parse_integer(std::string_view digits,
                                                        int base) noexcept {
    if (digits.empty()) {
        return std::nullopt;
    }
    std::int64_t value = 0;
    const char* begin = digits.data();
    const char* end = begin + digits.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value, base);
    if (ec != std::errc{} || ptr != end) {
        return std::nullopt;
    }
    return value;
}

[[nodiscard]] const std::unordered_map<std::string_view, TokenType>&
keyword_map() {
    static const std::unordered_map<std::string_view, TokenType> kKeywords = {
        {"struct", TokenType::Struct},
        {"if", TokenType::If},
        {"else", TokenType::Else},
        {"while", TokenType::While},
        {"for", TokenType::For},
        {"break", TokenType::Break},
        {"continue", TokenType::Continue},
        {"return", TokenType::Return},
        {"true", TokenType::True},
        {"false", TokenType::False},
        {"int", TokenType::Type},
        {"float", TokenType::Type},
        {"bool", TokenType::Type},
        {"void", TokenType::Type},
    };
    return kKeywords;
}

[[nodiscard]] std::optional<TokenType> lookup_delimiter(char ch) noexcept {
    switch (ch) {
        case ',':
            return TokenType::Comma;
        case ';':
            return TokenType::Semi;
        case '(':
            return TokenType::Lp;
        case ')':
            return TokenType::Rp;
        case '[':
            return TokenType::Lb;
        case ']':
            return TokenType::Rb;
        case '{':
            return TokenType::Lc;
        case '}':
            return TokenType::Rc;
        default:
            return std::nullopt;
    }
}

void push_token(LexResult& result, TokenType type, std::string_view lexeme,
                int line, int column,
                std::optional<std::int64_t> int_value = std::nullopt,
                std::optional<std::string> string_value = std::nullopt) {
    result.tokens.push_back(Token{
        .type = type,
        .lexeme = std::string(lexeme),
        .line = line,
        .column = column,
        .int_value = int_value,
        .string_value = std::move(string_value),
    });
}

void push_error(LexResult& result, int line, int column, std::string message) {
    result.diagnostics.push_back(Diagnostic{
        .kind = DiagnosticKind::Lexical,
        .line = line,
        .column = column,
        .message = std::move(message),
    });
}

}  // namespace

Lexer::Lexer(std::string_view source) noexcept : source_(source) {}

LexResult Lexer::tokenize() {
    pos_ = 0;
    line_ = 1;
    column_ = 1;
    LexResult result;
    while (!is_at_end()) {
        skip_whitespace();
        if (is_at_end()) {
            break;
        }
        scan_token(result);
    }

    const int eof_line = result.tokens.empty() ? 0 : line_;
    const int eof_column = result.tokens.empty() ? 0 : column_;
    push_token(result, TokenType::Eof, "#", eof_line, eof_column);
    return result;
}

bool Lexer::is_at_end() const noexcept { return pos_ >= source_.size(); }

char Lexer::peek() const noexcept {
    return is_at_end() ? '\0' : source_[pos_];
}

char Lexer::peek_next() const noexcept {
    return (pos_ + 1 >= source_.size()) ? '\0' : source_[pos_ + 1];
}

char Lexer::advance() noexcept {
    const char ch = source_[pos_++];
    if (ch == '\n') {
        ++line_;
        column_ = 1;
    } else {
        ++column_;
    }
    return ch;
}

void Lexer::skip_whitespace() noexcept {
    while (!is_at_end()) {
        const char ch = peek();
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            advance();
        } else {
            break;
        }
    }
}

void Lexer::scan_token(LexResult& result) {
    const char ch = peek();
    if (ch == '+' || ch == '-' || ch == '*' || ch == '%') {
        scan_arithmetic_operator(result);
        return;
    }
    if (ch == '"') {
        scan_string_literal(result);
        return;
    }
    if (is_ascii_digit(ch)) {
        scan_number(result);
        return;
    }
    if (is_identifier_start(ch)) {
        scan_identifier_or_keyword(result);
        return;
    }
    if (ch == '/') {
        scan_slash_or_comment(result);
        return;
    }
    if (ch == '&') {
        scan_logical_operator('&', TokenType::And, result);
        return;
    }
    if (ch == '|') {
        scan_logical_operator('|', TokenType::Or, result);
        return;
    }
    if (ch == '=' || ch == '<' || ch == '>' || ch == '!') {
        scan_relational_or_assign(result);
        return;
    }
    if (ch == '.') {
        scan_leading_dot_float(result);
        return;
    }
    if (lookup_delimiter(ch).has_value()) {
        scan_delimiter(result);
        return;
    }

    const int error_line = line_;
    const int error_column = column_;
    advance();
    push_error(result, error_line, error_column,
               std::string("unexpected character '") + ch + "'");
}

void Lexer::scan_identifier_or_keyword(LexResult& result) {
    const std::size_t start = pos_;
    const int token_line = line_;
    const int token_column = column_;
    while (!is_at_end() && is_identifier_part(peek())) {
        advance();
    }

    const std::string_view lexeme = source_.substr(start, pos_ - start);
    const auto& keywords = keyword_map();
    const auto it = keywords.find(lexeme);
    const TokenType type = (it != keywords.end()) ? it->second : TokenType::Id;
    push_token(result, type, lexeme, token_line, token_column);
}

void Lexer::scan_number(LexResult& result) {
    const std::size_t start = pos_;
    const int token_line = line_;
    const int token_column = column_;

    if (peek() == '0' && (peek_next() == 'x' || peek_next() == 'X')) {
        scan_hex_integer(start, token_line, token_column, result);
        return;
    }

    while (!is_at_end() && is_ascii_digit(peek())) {
        advance();
    }

    if (peek() == '.' || peek() == 'e' || peek() == 'E') {
        scan_float_tail(start, token_line, token_column, result);
        return;
    }

    const std::string_view lexeme = source_.substr(start, pos_ - start);
    const bool is_octal = lexeme.size() > 1 && lexeme.front() == '0';
    if (is_octal) {
        const bool valid_octal = std::ranges::all_of(
            lexeme, [](char digit) { return is_ascii_octal_digit(digit); });
        if (!valid_octal) {
            push_error(result, token_line, token_column,
                       "invalid octal integer literal '" +
                           std::string(lexeme) + "'");
            return;
        }
    }

    const auto parsed = parse_integer(lexeme, is_octal ? 8 : 10);
    if (!parsed.has_value()) {
        push_error(result, token_line, token_column,
                   "integer literal '" + std::string(lexeme) +
                       "' out of range");
        return;
    }

    push_token(result, TokenType::Int, lexeme, token_line, token_column,
               parsed);
}

void Lexer::scan_hex_integer(std::size_t start, int token_line,
                             int token_column, LexResult& result) {
    advance();  // '0'
    advance();  // 'x' or 'X'
    const std::size_t digits_start = pos_;
    while (!is_at_end() && is_ascii_hex_digit(peek())) {
        advance();
    }

    const std::string_view lexeme = source_.substr(start, pos_ - start);
    if (pos_ == digits_start) {
        push_error(result, token_line, token_column,
                   "invalid hexadecimal integer literal '" +
                       std::string(lexeme) + "'");
        return;
    }

    const std::string_view digits =
        source_.substr(digits_start, pos_ - digits_start);
    const auto parsed = parse_integer(digits, 16);
    if (!parsed.has_value()) {
        push_error(result, token_line, token_column,
                   "integer literal '" + std::string(lexeme) +
                       "' out of range");
        return;
    }

    push_token(result, TokenType::Int, lexeme, token_line, token_column,
               parsed);
}

void Lexer::scan_float_tail(std::size_t start, int token_line, int token_column,
                            LexResult& result) {
    if (peek() == '.') {
        advance();
        while (!is_at_end() && is_ascii_digit(peek())) {
            advance();
        }
    }

    if (peek() == 'e' || peek() == 'E') {
        if (!consume_exponent(token_line, token_column, result)) {
            return;
        }
    }

    const std::string_view lexeme = source_.substr(start, pos_ - start);
    push_token(result, TokenType::Float, lexeme, token_line, token_column);
}

void Lexer::scan_leading_dot_float(LexResult& result) {
    const std::size_t start = pos_;
    const int token_line = line_;
    const int token_column = column_;
    advance();  // '.'

    if (!is_ascii_digit(peek())) {
        push_token(result, TokenType::Dot, source_.substr(start, 1), token_line,
                   token_column);
        return;
    }

    while (!is_at_end() && is_ascii_digit(peek())) {
        advance();
    }
    if (peek() == 'e' || peek() == 'E') {
        if (!consume_exponent(token_line, token_column, result)) {
            return;
        }
    }

    const std::string_view lexeme = source_.substr(start, pos_ - start);
    push_token(result, TokenType::Float, lexeme, token_line, token_column);
}

bool Lexer::consume_exponent(int token_line, int token_column,
                             LexResult& result) {
    advance();  // 'e' or 'E'
    if (peek() == '+' || peek() == '-') {
        advance();
    }
    if (!is_ascii_digit(peek())) {
        push_error(result, token_line, token_column,
                   "malformed floating-point exponent");
        return false;
    }
    while (!is_at_end() && is_ascii_digit(peek())) {
        advance();
    }
    return true;
}

void Lexer::scan_slash_or_comment(LexResult& result) {
    const std::size_t start = pos_;
    const int token_line = line_;
    const int token_column = column_;
    advance();  // '/'

    if (peek() == '/') {
        advance();
        while (!is_at_end() && peek() != '\n') {
            advance();
        }
        return;
    }

    if (peek() == '*') {
        advance();
        while (!is_at_end()) {
            if (peek() == '*' && peek_next() == '/') {
                advance();
                advance();
                return;
            }
            advance();
        }
        push_error(result, token_line, token_column,
                   "unterminated block comment");
        return;
    }

    if (peek() == '=') {
        advance();
        push_token(result, TokenType::DivAssign, source_.substr(start, 2),
                   token_line, token_column);
        return;
    }

    push_token(result, TokenType::Div, source_.substr(start, 1), token_line,
               token_column);
}

void Lexer::scan_string_literal(LexResult& result) {
    const std::size_t start = pos_;
    const int token_line = line_;
    const int token_column = column_;
    advance();  // opening '"'

    std::string decoded;
    bool has_error = false;
    while (!is_at_end()) {
        const char ch = peek();
        if (ch == '"') {
            advance();
            if (!has_error) {
                push_token(result, TokenType::String,
                           source_.substr(start, pos_ - start), token_line,
                           token_column, std::nullopt, std::move(decoded));
            }
            return;
        }
        if (ch == '\n' || ch == '\r') {
            push_error(result, token_line, token_column,
                       "unterminated string literal");
            return;
        }
        if (ch == '\\') {
            const int esc_line = line_;
            const int esc_column = column_;
            advance();  // '\\'
            if (is_at_end() || peek() == '\n' || peek() == '\r') {
                push_error(result, token_line, token_column,
                           "unterminated string literal");
                return;
            }
            const char esc = advance();
            switch (esc) {
                case 'n':
                    decoded.push_back('\n');
                    break;
                case 't':
                    decoded.push_back('\t');
                    break;
                case 'r':
                    decoded.push_back('\r');
                    break;
                case '\\':
                    decoded.push_back('\\');
                    break;
                case '"':
                    decoded.push_back('"');
                    break;
                case '0':
                    decoded.push_back('\0');
                    break;
                default:
                    push_error(result, esc_line, esc_column,
                               std::string("invalid escape sequence '\\") +
                                   esc + "'");
                    has_error = true;
                    break;
            }
            continue;
        }
        decoded.push_back(advance());
    }

    push_error(result, token_line, token_column, "unterminated string literal");
}

void Lexer::scan_arithmetic_operator(LexResult& result) {
    const std::size_t start = pos_;
    const int token_line = line_;
    const int token_column = column_;
    const char first = advance();

    if (first == '+') {
        if (peek() == '+') {
            advance();
            push_token(result, TokenType::PlusPlus, source_.substr(start, 2),
                       token_line, token_column);
            return;
        }
        if (peek() == '=') {
            advance();
            push_token(result, TokenType::PlusAssign, source_.substr(start, 2),
                       token_line, token_column);
            return;
        }
        push_token(result, TokenType::Plus, source_.substr(start, 1),
                   token_line, token_column);
        return;
    }

    if (first == '-') {
        if (peek() == '-') {
            advance();
            push_token(result, TokenType::MinusMinus, source_.substr(start, 2),
                       token_line, token_column);
            return;
        }
        if (peek() == '=') {
            advance();
            push_token(result, TokenType::MinusAssign, source_.substr(start, 2),
                       token_line, token_column);
            return;
        }
        push_token(result, TokenType::Minus, source_.substr(start, 1),
                   token_line, token_column);
        return;
    }

    if (first == '*') {
        if (peek() == '=') {
            advance();
            push_token(result, TokenType::StarAssign, source_.substr(start, 2),
                       token_line, token_column);
            return;
        }
        push_token(result, TokenType::Star, source_.substr(start, 1),
                   token_line, token_column);
        return;
    }

    if (peek() == '=') {
        advance();
        push_token(result, TokenType::ModAssign, source_.substr(start, 2),
                   token_line, token_column);
        return;
    }
    push_token(result, TokenType::Mod, source_.substr(start, 1), token_line,
               token_column);
}

void Lexer::scan_logical_operator(char expected, TokenType type,
                                  LexResult& result) {
    const std::size_t start = pos_;
    const int token_line = line_;
    const int token_column = column_;
    advance();
    if (peek() == expected) {
        advance();
        push_token(result, type, source_.substr(start, 2), token_line,
                   token_column);
        return;
    }
    push_error(result, token_line, token_column,
               std::string("unexpected character '") + expected + "'");
}

void Lexer::scan_relational_or_assign(LexResult& result) {
    const std::size_t start = pos_;
    const int token_line = line_;
    const int token_column = column_;
    const char first = advance();

    if (peek() == '=') {
        advance();
        TokenType type = TokenType::Equal;
        if (first == '!') {
            type = TokenType::NotEqual;
        } else if (first == '<') {
            type = TokenType::LessEqual;
        } else if (first == '>') {
            type = TokenType::GreaterEqual;
        }
        push_token(result, type, source_.substr(start, 2), token_line,
                   token_column);
        return;
    }

    TokenType type = TokenType::Less;
    if (first == '=') {
        type = TokenType::AssignOp;
    } else if (first == '!') {
        type = TokenType::Not;
    } else if (first == '>') {
        type = TokenType::Greater;
    }
    push_token(result, type, source_.substr(start, 1), token_line,
               token_column);
}

void Lexer::scan_delimiter(LexResult& result) {
    const std::size_t start = pos_;
    const int token_line = line_;
    const int token_column = column_;
    const char ch = advance();
    const auto delimiter = lookup_delimiter(ch);
    if (delimiter.has_value()) {
        push_token(result, *delimiter, source_.substr(start, 1), token_line,
                   token_column);
    }
}

}  // namespace minicc
