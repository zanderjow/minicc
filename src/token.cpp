#include "minicc/token.h"

#include <string_view>

namespace minicc {

std::string_view token_type_name(TokenType type) noexcept {
    switch (type) {
        case TokenType::Struct:
            return "STRUCT";
        case TokenType::If:
            return "IF";
        case TokenType::Else:
            return "ELSE";
        case TokenType::While:
            return "WHILE";
        case TokenType::Return:
            return "RETURN";
        case TokenType::Type:
            return "TYPE";
        case TokenType::Id:
            return "ID";
        case TokenType::Int:
            return "INT";
        case TokenType::Float:
            return "FLOAT";
        case TokenType::Plus:
            return "PLUS";
        case TokenType::Minus:
            return "MINUS";
        case TokenType::Star:
            return "STAR";
        case TokenType::Div:
            return "DIV";
        case TokenType::And:
            return "AND";
        case TokenType::Or:
            return "OR";
        case TokenType::Not:
            return "NOT";
        case TokenType::AssignOp:
            return "ASSIGNOP";
        case TokenType::RelOp:
            return "RELOP";
        case TokenType::Comma:
            return "COMMA";
        case TokenType::Semi:
            return "SEMI";
        case TokenType::Lp:
            return "LP";
        case TokenType::Rp:
            return "RP";
        case TokenType::Lb:
            return "LB";
        case TokenType::Rb:
            return "RB";
        case TokenType::Lc:
            return "LC";
        case TokenType::Rc:
            return "RC";
        case TokenType::Dot:
            return "DOT";
        case TokenType::Eof:
            return "#";
    }
    return "UNKNOWN";
}

}  // namespace minicc
