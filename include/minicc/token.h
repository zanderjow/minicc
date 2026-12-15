#ifndef MINICC_TOKEN_H
#define MINICC_TOKEN_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace minicc {

enum class TokenType : std::uint8_t {
    Struct,
    If,
    Else,
    While,
    For,
    Break,
    Continue,
    Return,
    True,
    False,

    Type,
    Id,

    Int,
    Float,
    String,

    Plus,
    Minus,
    Star,
    Div,
    Mod,
    PlusPlus,
    MinusMinus,
    And,
    Or,
    Not,
    AssignOp,
    PlusAssign,
    MinusAssign,
    StarAssign,
    DivAssign,
    ModAssign,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,

    Comma,
    Semi,
    Lp,
    Rp,
    Lb,
    Rb,
    Lc,
    Rc,
    Dot,

    Eof,
};

struct Token {
    TokenType type{TokenType::Eof};
    std::string lexeme;
    int line{0};
    int column{0};
    std::optional<std::int64_t> int_value;
    std::optional<std::string> string_value;
};

[[nodiscard]] std::string_view token_type_name(TokenType type) noexcept;

}  // namespace minicc

#endif  // MINICC_TOKEN_H
