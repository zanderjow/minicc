#include "minicc/parser.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "minicc/ast.h"
#include "minicc/diagnostic.h"
#include "minicc/token.h"

namespace minicc {

namespace {

constexpr int kPrefixBindingPower = 80;

struct InfixInfo {
    int left_bp{0};
    int right_bp{0};
    bool is_assign{false};
    BinaryOp op{BinaryOp::Add};
};

[[nodiscard]] std::optional<InfixInfo> lookup_relop(
    std::string_view lexeme) noexcept {
    if (lexeme == "==") {
        return InfixInfo{
            .left_bp = 40, .right_bp = 41, .op = BinaryOp::Equal};
    }
    if (lexeme == "!=") {
        return InfixInfo{
            .left_bp = 40, .right_bp = 41, .op = BinaryOp::NotEqual};
    }
    if (lexeme == "<") {
        return InfixInfo{
            .left_bp = 50, .right_bp = 51, .op = BinaryOp::Less};
    }
    if (lexeme == "<=") {
        return InfixInfo{
            .left_bp = 50, .right_bp = 51, .op = BinaryOp::LessEqual};
    }
    if (lexeme == ">") {
        return InfixInfo{
            .left_bp = 50, .right_bp = 51, .op = BinaryOp::Greater};
    }
    if (lexeme == ">=") {
        return InfixInfo{
            .left_bp = 50, .right_bp = 51, .op = BinaryOp::GreaterEqual};
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<InfixInfo> lookup_infix(const Token& token) noexcept {
    switch (token.type) {
        case TokenType::AssignOp:
            return InfixInfo{
                .left_bp = 10, .right_bp = 10, .is_assign = true};
        case TokenType::Or:
            return InfixInfo{
                .left_bp = 20, .right_bp = 21, .op = BinaryOp::LogicalOr};
        case TokenType::And:
            return InfixInfo{
                .left_bp = 30, .right_bp = 31, .op = BinaryOp::LogicalAnd};
        case TokenType::RelOp:
            return lookup_relop(token.lexeme);
        case TokenType::Plus:
            return InfixInfo{
                .left_bp = 60, .right_bp = 61, .op = BinaryOp::Add};
        case TokenType::Minus:
            return InfixInfo{
                .left_bp = 60, .right_bp = 61, .op = BinaryOp::Sub};
        case TokenType::Star:
            return InfixInfo{
                .left_bp = 70, .right_bp = 71, .op = BinaryOp::Mul};
        case TokenType::Div:
            return InfixInfo{
                .left_bp = 70, .right_bp = 71, .op = BinaryOp::Div};
        default:
            return std::nullopt;
    }
}

[[nodiscard]] bool is_stmt_sync_token(TokenType type) noexcept {
    switch (type) {
        case TokenType::Type:
        case TokenType::If:
        case TokenType::While:
        case TokenType::Return:
        case TokenType::Lc:
        case TokenType::Rc:
        case TokenType::Eof:
            return true;
        default:
            return false;
    }
}

class ParserImpl {
public:
    explicit ParserImpl(std::span<const Token> tokens) noexcept
        : tokens_(tokens) {}

    [[nodiscard]] ParseResult parse() {
        auto program = std::make_unique<Program>();

        while (!is_at_end()) {
            const std::size_t before = cursor_;
            if (!parse_top_level(*program)) {
                synchronize_top_level();
                if (cursor_ == before && !is_at_end()) {
                    advance();
                }
            }
        }

        ParseResult result;
        result.diagnostics = std::move(diagnostics_);
        if (result.diagnostics.empty()) {
            result.program = std::move(program);
        }
        return result;
    }

private:
    [[nodiscard]] const Token& peek(std::size_t offset = 0) const noexcept {
        if (cursor_ + offset >= tokens_.size()) {
            return eof_fallback_;
        }
        return tokens_[cursor_ + offset];
    }

    [[nodiscard]] bool is_at_end() const noexcept {
        return peek().type == TokenType::Eof;
    }

    const Token& advance() noexcept {
        const Token& current = peek();
        if (cursor_ < tokens_.size()) {
            ++cursor_;
        }
        return current;
    }

    [[nodiscard]] bool match(TokenType type) noexcept {
        if (peek().type != type) {
            return false;
        }
        advance();
        return true;
    }

    void report_error(int line, int column, std::string message) {
        diagnostics_.push_back(Diagnostic{
            .kind = DiagnosticKind::Syntactical,
            .line = line,
            .column = column,
            .message = std::move(message),
        });
    }

    void error_at_current(std::string message) {
        const Token& current = peek();
        report_error(current.line, current.column, std::move(message));
    }

    [[nodiscard]] const Token* expect(TokenType expected,
                                      std::string_view message) {
        if (peek().type == expected) {
            return &advance();
        }
        error_at_current(std::string(message));
        return nullptr;
    }

    void synchronize_stmt() noexcept {
        while (!is_at_end()) {
            if (peek().type == TokenType::Semi) {
                advance();
                return;
            }
            if (is_stmt_sync_token(peek().type)) {
                return;
            }
            advance();
        }
    }

    void synchronize_top_level() noexcept {
        while (!is_at_end()) {
            if (peek().type == TokenType::Semi ||
                peek().type == TokenType::Rc) {
                advance();
                return;
            }
            if (peek().type == TokenType::Type) {
                return;
            }
            advance();
        }
    }

    [[nodiscard]] bool parse_top_level(Program& program) {
        const Token* type_tok = expect(TokenType::Type, "expected type specifier");
        if (type_tok == nullptr) {
            return false;
        }
        const Token* name_tok = expect(TokenType::Id, "expected identifier");
        if (name_tok == nullptr) {
            return false;
        }

        if (peek().type == TokenType::Lp) {
            auto fn = parse_function_decl(*type_tok, *name_tok);
            if (!fn.has_value()) {
                return false;
            }
            program.declarations.emplace_back(std::move(*fn));
            return true;
        }

        std::vector<VarDecl> vars;
        if (!parse_var_decl_tail(type_tok->lexeme, *name_tok, vars)) {
            return false;
        }
        for (auto& var : vars) {
            program.declarations.emplace_back(std::move(var));
        }
        return true;
    }

    [[nodiscard]] std::optional<FunctionDecl> parse_function_decl(
        const Token& type_tok, const Token& name_tok) {
        if (expect(TokenType::Lp, "expected '(' after function name") ==
            nullptr) {
            return std::nullopt;
        }

        std::vector<ParamDecl> params;
        if (peek().type != TokenType::Rp) {
            if (!parse_param_list(params)) {
                return std::nullopt;
            }
        }

        if (expect(TokenType::Rp, "expected ')' after parameter list") ==
            nullptr) {
            return std::nullopt;
        }

        StmtPtr body = parse_block();
        if (body == nullptr) {
            return std::nullopt;
        }

        return FunctionDecl{
            .return_type = type_tok.lexeme,
            .name = name_tok.lexeme,
            .params = std::move(params),
            .body = std::move(body),
            .line = type_tok.line,
            .column = type_tok.column,
        };
    }

    [[nodiscard]] bool parse_param_list(std::vector<ParamDecl>& params) {
        do {
            const Token* param_type =
                expect(TokenType::Type, "expected parameter type");
            if (param_type == nullptr) {
                return false;
            }
            const Token* param_name =
                expect(TokenType::Id, "expected parameter name");
            if (param_name == nullptr) {
                return false;
            }
            params.push_back(ParamDecl{
                .type_name = param_type->lexeme,
                .name = param_name->lexeme,
                .line = param_name->line,
                .column = param_name->column,
            });
        } while (match(TokenType::Comma));
        return true;
    }

    [[nodiscard]] bool parse_var_decl_tail(std::string_view type_name,
                                           const Token& first_name,
                                           std::vector<VarDecl>& out) {
        const Token* current_name = &first_name;
        while (true) {
            ExprPtr init;
            if (match(TokenType::AssignOp)) {
                init = parse_expression();
                if (init == nullptr) {
                    return false;
                }
            }
            out.push_back(VarDecl{
                .type_name = std::string(type_name),
                .name = current_name->lexeme,
                .initializer = std::move(init),
                .line = current_name->line,
                .column = current_name->column,
            });

            if (!match(TokenType::Comma)) {
                break;
            }
            current_name =
                expect(TokenType::Id, "expected variable name after ','");
            if (current_name == nullptr) {
                return false;
            }
        }

        return expect(TokenType::Semi, "expected ';' after declaration") !=
               nullptr;
    }

    [[nodiscard]] StmtPtr parse_block() {
        const Token* lbrace = expect(TokenType::Lc, "expected '{'");
        if (lbrace == nullptr) {
            return nullptr;
        }

        BlockStmt block;
        while (!is_at_end() && peek().type != TokenType::Rc) {
            const std::size_t before = cursor_;
            if (peek().type == TokenType::Type) {
                if (!parse_local_var_decls(block.statements)) {
                    synchronize_stmt();
                }
            } else {
                StmtPtr stmt = parse_stmt();
                if (stmt != nullptr) {
                    block.statements.push_back(std::move(stmt));
                } else {
                    synchronize_stmt();
                }
            }

            if (cursor_ == before && !is_at_end() &&
                peek().type != TokenType::Rc) {
                advance();
            }
        }

        if (expect(TokenType::Rc, "expected '}' to close block") == nullptr) {
            return nullptr;
        }
        return make_stmt(lbrace->line, lbrace->column, std::move(block));
    }

    [[nodiscard]] bool parse_local_var_decls(std::vector<StmtPtr>& out) {
        const Token& type_tok = advance();
        const Token* name_tok =
            expect(TokenType::Id, "expected variable name");
        if (name_tok == nullptr) {
            return false;
        }

        std::vector<VarDecl> vars;
        if (!parse_var_decl_tail(type_tok.lexeme, *name_tok, vars)) {
            return false;
        }
        for (auto& var : vars) {
            const int var_line = var.line;
            const int var_column = var.column;
            out.push_back(make_stmt(var_line, var_column, std::move(var)));
        }
        return true;
    }

    [[nodiscard]] StmtPtr parse_stmt() {
        switch (peek().type) {
            case TokenType::Lc:
                return parse_block();
            case TokenType::If:
                return parse_if_stmt();
            case TokenType::While:
                return parse_while_stmt();
            case TokenType::Return:
                return parse_return_stmt();
            case TokenType::Semi: {
                const Token& semi = advance();
                return make_stmt(semi.line, semi.column,
                                 ExprStmt{.expression = nullptr});
            }
            default:
                return parse_expr_stmt();
        }
    }

    [[nodiscard]] StmtPtr parse_if_stmt() {
        const Token& if_tok = advance();
        if (expect(TokenType::Lp, "expected '(' after 'if'") == nullptr) {
            return nullptr;
        }
        ExprPtr condition = parse_expression();
        if (condition == nullptr) {
            return nullptr;
        }
        if (expect(TokenType::Rp, "expected ')' after 'if' condition") ==
            nullptr) {
            return nullptr;
        }

        StmtPtr then_branch = parse_stmt();
        if (then_branch == nullptr) {
            return nullptr;
        }

        StmtPtr else_branch;
        if (match(TokenType::Else)) {
            else_branch = parse_stmt();
            if (else_branch == nullptr) {
                return nullptr;
            }
        }

        return make_stmt(if_tok.line, if_tok.column,
                         IfStmt{
                             .condition = std::move(condition),
                             .then_branch = std::move(then_branch),
                             .else_branch = std::move(else_branch),
                         });
    }

    [[nodiscard]] StmtPtr parse_while_stmt() {
        const Token& while_tok = advance();
        if (expect(TokenType::Lp, "expected '(' after 'while'") == nullptr) {
            return nullptr;
        }
        ExprPtr condition = parse_expression();
        if (condition == nullptr) {
            return nullptr;
        }
        if (expect(TokenType::Rp, "expected ')' after 'while' condition") ==
            nullptr) {
            return nullptr;
        }

        StmtPtr body = parse_stmt();
        if (body == nullptr) {
            return nullptr;
        }

        return make_stmt(while_tok.line, while_tok.column,
                         WhileStmt{
                             .condition = std::move(condition),
                             .body = std::move(body),
                         });
    }

    [[nodiscard]] StmtPtr parse_return_stmt() {
        const Token& ret_tok = advance();
        ExprPtr value;
        if (peek().type != TokenType::Semi) {
            value = parse_expression();
            if (value == nullptr) {
                return nullptr;
            }
        }
        if (expect(TokenType::Semi, "expected ';' after return statement") ==
            nullptr) {
            return nullptr;
        }
        return make_stmt(ret_tok.line, ret_tok.column,
                         ReturnStmt{.value = std::move(value)});
    }

    [[nodiscard]] StmtPtr parse_expr_stmt() {
        const int line = peek().line;
        const int column = peek().column;
        ExprPtr expr = parse_expression();
        if (expr == nullptr) {
            return nullptr;
        }
        if (expect(TokenType::Semi, "expected ';' after expression") ==
            nullptr) {
            return nullptr;
        }
        return make_stmt(line, column, ExprStmt{.expression = std::move(expr)});
    }

    [[nodiscard]] ExprPtr parse_expression(int min_bp = 0) {
        ExprPtr lhs = parse_prefix();
        if (lhs == nullptr) {
            return nullptr;
        }

        while (true) {
            const auto info = lookup_infix(peek());
            if (!info.has_value() || info->left_bp < min_bp) {
                break;
            }

            const Token& op_tok = advance();
            ExprPtr rhs = parse_expression(info->right_bp);
            if (rhs == nullptr) {
                return nullptr;
            }

            if (info->is_assign) {
                lhs = make_expr(op_tok.line, op_tok.column,
                                AssignExpr{
                                    .target = std::move(lhs),
                                    .value = std::move(rhs),
                                });
            } else {
                lhs = make_expr(op_tok.line, op_tok.column,
                                BinaryExpr{
                                    .op = info->op,
                                    .lhs = std::move(lhs),
                                    .rhs = std::move(rhs),
                                });
            }
        }

        return lhs;
    }

    [[nodiscard]] ExprPtr parse_prefix() {
        switch (peek().type) {
            case TokenType::Minus:
                return parse_unary(UnaryOp::Negate);
            case TokenType::Not:
                return parse_unary(UnaryOp::LogicalNot);
            case TokenType::Lp:
                return parse_grouped();
            case TokenType::Int: {
                const Token& tok = advance();
                const std::int64_t val = tok.int_value.value_or(0);
                return make_expr(tok.line, tok.column,
                                 LiteralExpr{
                                     .value = val,
                                     .raw_lexeme = tok.lexeme,
                                 });
            }
            case TokenType::Float: {
                const Token& tok = advance();
                const double val = std::strtod(tok.lexeme.c_str(), nullptr);
                return make_expr(tok.line, tok.column,
                                 LiteralExpr{
                                     .value = val,
                                     .raw_lexeme = tok.lexeme,
                                 });
            }
            case TokenType::Id: {
                const Token& id_tok = advance();
                if (peek().type == TokenType::Lp) {
                    return parse_call_expr(id_tok);
                }
                return make_expr(id_tok.line, id_tok.column,
                                 VarExpr{.name = id_tok.lexeme});
            }
            default:
                error_at_current("expected expression");
                return nullptr;
        }
    }

    [[nodiscard]] ExprPtr parse_unary(UnaryOp op) {
        const Token& op_tok = advance();
        ExprPtr operand = parse_expression(kPrefixBindingPower);
        if (operand == nullptr) {
            return nullptr;
        }
        return make_expr(op_tok.line, op_tok.column,
                         UnaryExpr{.op = op, .operand = std::move(operand)});
    }

    [[nodiscard]] ExprPtr parse_grouped() {
        advance();  // '('
        ExprPtr inner = parse_expression();
        if (inner == nullptr) {
            return nullptr;
        }
        if (expect(TokenType::Rp, "expected ')' after expression") == nullptr) {
            return nullptr;
        }
        return inner;
    }

    [[nodiscard]] ExprPtr parse_call_expr(const Token& id_tok) {
        advance();  // '('
        std::vector<ExprPtr> args;
        if (peek().type != TokenType::Rp) {
            do {
                ExprPtr arg = parse_expression();
                if (arg == nullptr) {
                    return nullptr;
                }
                args.push_back(std::move(arg));
            } while (match(TokenType::Comma));
        }
        if (expect(TokenType::Rp, "expected ')' after arguments") == nullptr) {
            return nullptr;
        }
        return make_expr(id_tok.line, id_tok.column,
                         CallExpr{
                             .callee = id_tok.lexeme,
                             .arguments = std::move(args),
                         });
    }

    std::span<const Token> tokens_;
    std::size_t cursor_{0};
    std::vector<Diagnostic> diagnostics_;
    Token eof_fallback_{
        .type = TokenType::Eof,
        .lexeme = "#",
        .line = 0,
        .column = 0,
        .int_value = std::nullopt,
    };
};

}  // namespace

Parser::Parser(std::span<const Token> tokens) noexcept : tokens_(tokens) {}

ParseResult Parser::parse() const {
    ParserImpl impl(tokens_);
    return impl.parse();
}

}  // namespace minicc
