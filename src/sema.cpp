#include "minicc/sema.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "minicc/ast.h"
#include "minicc/detail/utils.h"
#include "minicc/diagnostic.h"

namespace minicc {

namespace {

[[nodiscard]] bool is_numeric(TypeKind type) noexcept {
    return type == TypeKind::Int || type == TypeKind::Float;
}

[[nodiscard]] bool is_assignable(TypeKind target, TypeKind source) noexcept {
    if (target == TypeKind::Error || source == TypeKind::Error) {
        return true;
    }
    if (target == source) {
        return true;
    }
    return target == TypeKind::Float && source == TypeKind::Int;
}

class ScopeGuard {
public:
    explicit ScopeGuard(SymbolTable& table) : table_(table) {
        table_.enter_scope();
    }

    ~ScopeGuard() noexcept { table_.exit_scope(); }

    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;
    ScopeGuard(ScopeGuard&&) = delete;
    ScopeGuard& operator=(ScopeGuard&&) = delete;

private:
    SymbolTable& table_;
};

class SemaImpl {
public:
    explicit SemaImpl(const Program& program) noexcept : program_(program) {}

    [[nodiscard]] SemaResult analyze() {
        register_builtins();
        register_functions();
        check_top_level_declarations();

        SemaResult result;
        result.diagnostics = std::move(diagnostics_);
        result.expr_types = std::move(expr_types_);
        return result;
    }

private:
    void report_error(int line, int column, std::string message) {
        diagnostics_.push_back(Diagnostic{
            .kind = DiagnosticKind::Semantic,
            .line = line,
            .column = column,
            .message = std::move(message),
        });
    }

    [[nodiscard]] TypeKind resolve_type(std::string_view name, int line,
                                        int column) {
        const auto parsed = parse_type_name(name);
        if (parsed.has_value()) {
            return *parsed;
        }
        report_error(line, column, "unknown type '" + std::string(name) + "'");
        return TypeKind::Error;
    }

    void register_builtins() {
        Symbol print_sym{
            .kind = SymbolKind::Function,
            .name = "print",
            .type = TypeKind::Int,
            .param_types = {},
            .line = 0,
            .column = 0,
            .is_builtin = true,
        };
        (void)symbols_.declare(print_sym);
    }

    void register_functions() {
        for (const auto& decl : program_.declarations) {
            const auto* fn = std::get_if<FunctionDecl>(&decl);
            if (fn == nullptr) {
                continue;
            }

            const TypeKind ret_type =
                resolve_type(fn->return_type, fn->line, fn->column);
            std::vector<TypeKind> param_types;
            param_types.reserve(fn->params.size());
            for (const auto& param : fn->params) {
                param_types.push_back(
                    resolve_type(param.type_name, param.line, param.column));
            }

            Symbol symbol{
                .kind = SymbolKind::Function,
                .name = fn->name,
                .type = ret_type,
                .param_types = std::move(param_types),
                .line = fn->line,
                .column = fn->column,
            };
            if (!symbols_.declare(symbol)) {
                report_error(fn->line, fn->column,
                             "redefinition of function '" + fn->name + "'");
            }
        }
    }

    void check_top_level_declarations() {
        for (const auto& decl : program_.declarations) {
            std::visit(
                detail::Overloaded{
                    [&](const FunctionDecl& fn) { check_function_decl(fn); },
                    [&](const VarDecl& var) { check_var_decl(var); },
                },
                decl);
        }
    }

    void check_function_decl(const FunctionDecl& fn) {
        const ScopeGuard guard(symbols_);
        const TypeKind prev_return_type = current_return_type_;
        current_return_type_ =
            parse_type_name(fn.return_type).value_or(TypeKind::Error);

        for (const auto& param : fn.params) {
            const TypeKind param_type =
                parse_type_name(param.type_name).value_or(TypeKind::Error);
            Symbol param_sym{
                .kind = SymbolKind::Variable,
                .name = param.name,
                .type = param_type,
                .param_types = {},
                .line = param.line,
                .column = param.column,
            };
            if (!symbols_.declare(param_sym)) {
                report_error(param.line, param.column,
                             "redefinition of parameter '" + param.name + "'");
            }
        }

        if (fn.body != nullptr) {
            if (const auto* block = std::get_if<BlockStmt>(&fn.body->node);
                block != nullptr) {
                for (const auto& stmt : block->statements) {
                    if (stmt != nullptr) {
                        check_stmt(*stmt);
                    }
                }
            } else {
                check_stmt(*fn.body);
            }
        }

        current_return_type_ = prev_return_type;
    }

    void check_var_decl(const VarDecl& var) {
        const TypeKind var_type =
            resolve_type(var.type_name, var.line, var.column);

        if (var.initializer != nullptr) {
            const TypeKind init_type = check_expr(*var.initializer);
            if (!is_assignable(var_type, init_type)) {
                report_error(var.initializer->line, var.initializer->column,
                             "cannot initialize variable '" + var.name +
                                 "' of type '" +
                                 std::string(type_name(var_type)) +
                                 "' with value of type '" +
                                 std::string(type_name(init_type)) + "'");
            }
        }

        Symbol symbol{
            .kind = SymbolKind::Variable,
            .name = var.name,
            .type = var_type,
            .param_types = {},
            .line = var.line,
            .column = var.column,
        };
        if (!symbols_.declare(symbol)) {
            report_error(var.line, var.column,
                         "redefinition of '" + var.name + "'");
        }
    }

    void check_stmt(const Stmt& stmt) {
        std::visit(
            detail::Overloaded{
                [&](const BlockStmt& block) { check_block_stmt(block); },
                [&](const IfStmt& if_stmt) { check_if_stmt(if_stmt); },
                [&](const WhileStmt& while_stmt) {
                    check_while_stmt(while_stmt);
                },
                [&](const ReturnStmt& ret) {
                    check_return_stmt(ret, stmt.line, stmt.column);
                },
                [&](const ExprStmt& expr_stmt) {
                    if (expr_stmt.expression != nullptr) {
                        (void)check_expr(*expr_stmt.expression);
                    }
                },
                [&](const VarDecl& var) { check_var_decl(var); },
            },
            stmt.node);
    }

    void check_block_stmt(const BlockStmt& block) {
        const ScopeGuard guard(symbols_);
        for (const auto& child : block.statements) {
            if (child != nullptr) {
                check_stmt(*child);
            }
        }
    }

    void check_condition(const Expr& condition) {
        const TypeKind cond_type = check_expr(condition);
        if (cond_type != TypeKind::Error && !is_numeric(cond_type)) {
            report_error(condition.line, condition.column,
                         "condition must have numeric type, got '" +
                             std::string(type_name(cond_type)) + "'");
        }
    }

    void check_if_stmt(const IfStmt& if_stmt) {
        if (if_stmt.condition != nullptr) {
            check_condition(*if_stmt.condition);
        }
        if (if_stmt.then_branch != nullptr) {
            check_stmt(*if_stmt.then_branch);
        }
        if (if_stmt.else_branch != nullptr) {
            check_stmt(*if_stmt.else_branch);
        }
    }

    void check_while_stmt(const WhileStmt& while_stmt) {
        if (while_stmt.condition != nullptr) {
            check_condition(*while_stmt.condition);
        }
        if (while_stmt.body != nullptr) {
            check_stmt(*while_stmt.body);
        }
    }

    void check_return_stmt(const ReturnStmt& ret, int line, int column) {
        if (ret.value == nullptr) {
            if (current_return_type_ != TypeKind::Error) {
                report_error(line, column,
                             "missing return value in function returning '" +
                                 std::string(type_name(current_return_type_)) +
                                 "'");
            }
            return;
        }

        const TypeKind value_type = check_expr(*ret.value);
        if (!is_assignable(current_return_type_, value_type)) {
            report_error(ret.value->line, ret.value->column,
                         "cannot convert return value of type '" +
                             std::string(type_name(value_type)) +
                             "' to return type '" +
                             std::string(type_name(current_return_type_)) +
                             "'");
        }
    }

    [[nodiscard]] TypeKind check_expr(const Expr& expr) {
        const TypeKind result_type = std::visit(
            detail::Overloaded{
                [&](const LiteralExpr& lit) { return check_literal_expr(lit); },
                [&](const VarExpr& var) {
                    return check_var_expr(var, expr.line, expr.column);
                },
                [&](const UnaryExpr& unary) {
                    return check_unary_expr(unary, expr.line, expr.column);
                },
                [&](const BinaryExpr& binary) {
                    return check_binary_expr(binary, expr.line, expr.column);
                },
                [&](const AssignExpr& assign) {
                    return check_assign_expr(assign, expr.line, expr.column);
                },
                [&](const CallExpr& call) {
                    return check_call_expr(call, expr.line, expr.column);
                },
            },
            expr.node);

        expr_types_[&expr] = result_type;
        return result_type;
    }

    [[nodiscard]] static TypeKind check_literal_expr(
        const LiteralExpr& lit) noexcept {
        return std::holds_alternative<std::int64_t>(lit.value)
                   ? TypeKind::Int
                   : TypeKind::Float;
    }

    [[nodiscard]] TypeKind check_var_expr(const VarExpr& var, int line,
                                          int column) {
        const Symbol* sym = symbols_.lookup(var.name);
        if (sym == nullptr) {
            report_error(line, column,
                         "use of undeclared identifier '" + var.name + "'");
            return TypeKind::Error;
        }
        if (sym->kind != SymbolKind::Variable) {
            report_error(line, column,
                         "'" + var.name + "' is a function, not a variable");
            return TypeKind::Error;
        }
        return sym->type;
    }

    [[nodiscard]] TypeKind check_unary_expr(const UnaryExpr& unary, int line,
                                            int column) {
        if (unary.operand == nullptr) {
            return TypeKind::Error;
        }
        const TypeKind operand_type = check_expr(*unary.operand);
        if (operand_type == TypeKind::Error) {
            return TypeKind::Error;
        }
        if (!is_numeric(operand_type)) {
            report_error(line, column,
                         "invalid operand type '" +
                             std::string(type_name(operand_type)) +
                             "' for unary '" +
                             std::string(unary_op_symbol(unary.op)) + "'");
            return TypeKind::Error;
        }
        if (unary.op == UnaryOp::LogicalNot) {
            return TypeKind::Int;
        }
        return operand_type;
    }

    [[nodiscard]] TypeKind check_binary_expr(const BinaryExpr& binary, int line,
                                             int column) {
        if (binary.lhs == nullptr || binary.rhs == nullptr) {
            return TypeKind::Error;
        }
        const TypeKind lhs_type = check_expr(*binary.lhs);
        const TypeKind rhs_type = check_expr(*binary.rhs);
        if (lhs_type == TypeKind::Error || rhs_type == TypeKind::Error) {
            return TypeKind::Error;
        }
        if (!is_numeric(lhs_type) || !is_numeric(rhs_type)) {
            report_error(line, column,
                         "invalid operand types '" +
                             std::string(type_name(lhs_type)) + "' and '" +
                             std::string(type_name(rhs_type)) +
                             "' for binary '" +
                             std::string(binary_op_symbol(binary.op)) + "'");
            return TypeKind::Error;
        }

        switch (binary.op) {
            case BinaryOp::Add:
            case BinaryOp::Sub:
            case BinaryOp::Mul:
            case BinaryOp::Div:
                return (lhs_type == TypeKind::Float ||
                        rhs_type == TypeKind::Float)
                           ? TypeKind::Float
                           : TypeKind::Int;
            case BinaryOp::Equal:
            case BinaryOp::NotEqual:
            case BinaryOp::Less:
            case BinaryOp::LessEqual:
            case BinaryOp::Greater:
            case BinaryOp::GreaterEqual:
            case BinaryOp::LogicalAnd:
            case BinaryOp::LogicalOr:
                return TypeKind::Int;
        }
        return TypeKind::Error;
    }

    [[nodiscard]] TypeKind check_assign_expr(const AssignExpr& assign, int line,
                                             int column) {
        const TypeKind rhs_type = (assign.value != nullptr)
                                      ? check_expr(*assign.value)
                                      : TypeKind::Error;
        if (assign.target == nullptr) {
            return TypeKind::Error;
        }

        if (!std::holds_alternative<VarExpr>(assign.target->node)) {
            (void)check_expr(*assign.target);
            report_error(assign.target->line, assign.target->column,
                         "expression is not assignable");
            return TypeKind::Error;
        }

        const TypeKind lhs_type = check_expr(*assign.target);
        if (lhs_type == TypeKind::Error || rhs_type == TypeKind::Error) {
            return TypeKind::Error;
        }
        if (!is_assignable(lhs_type, rhs_type)) {
            report_error(line, column,
                         "cannot assign value of type '" +
                             std::string(type_name(rhs_type)) +
                             "' to variable of type '" +
                             std::string(type_name(lhs_type)) + "'");
            return TypeKind::Error;
        }
        return lhs_type;
    }

    void check_builtin_print_call(const CallExpr& call,
                                  const std::vector<TypeKind>& arg_types,
                                  int line, int column) {
        if (call.arguments.size() != 1) {
            report_error(line, column,
                         "function 'print' expects 1 argument(s), but got " +
                             std::to_string(call.arguments.size()));
            return;
        }
        if (arg_types[0] != TypeKind::Error && !is_numeric(arg_types[0])) {
            const int arg_line =
                call.arguments[0] != nullptr ? call.arguments[0]->line : line;
            const int arg_column = call.arguments[0] != nullptr
                                       ? call.arguments[0]->column
                                       : column;
            report_error(arg_line, arg_column,
                         "builtin 'print' expects a numeric argument, got '" +
                             std::string(type_name(arg_types[0])) + "'");
        }
    }

    void check_call_arguments(const CallExpr& call, const Symbol& sym,
                              const std::vector<TypeKind>& arg_types, int line,
                              int column) {
        if (call.arguments.size() != sym.param_types.size()) {
            report_error(line, column,
                         "function '" + call.callee + "' expects " +
                             std::to_string(sym.param_types.size()) +
                             " argument(s), but got " +
                             std::to_string(call.arguments.size()));
        }

        const std::size_t pair_count =
            std::min(call.arguments.size(), sym.param_types.size());
        for (std::size_t idx = 0; idx < pair_count; ++idx) {
            const TypeKind expected = sym.param_types[idx];
            const TypeKind actual = arg_types[idx];
            if (!is_assignable(expected, actual)) {
                const int arg_line = call.arguments[idx] != nullptr
                                         ? call.arguments[idx]->line
                                         : line;
                const int arg_column = call.arguments[idx] != nullptr
                                           ? call.arguments[idx]->column
                                           : column;
                report_error(arg_line, arg_column,
                             "cannot convert argument " +
                                 std::to_string(idx + 1) + " of type '" +
                                 std::string(type_name(actual)) +
                                 "' to parameter type '" +
                                 std::string(type_name(expected)) + "'");
            }
        }
    }

    [[nodiscard]] TypeKind check_call_expr(const CallExpr& call, int line,
                                           int column) {
        std::vector<TypeKind> arg_types;
        arg_types.reserve(call.arguments.size());
        for (const auto& arg : call.arguments) {
            if (arg != nullptr) {
                arg_types.push_back(check_expr(*arg));
            } else {
                arg_types.push_back(TypeKind::Error);
            }
        }

        const Symbol* sym = symbols_.lookup(call.callee);
        if (sym == nullptr) {
            report_error(line, column,
                         "call to undeclared function '" + call.callee + "'");
            return TypeKind::Error;
        }
        if (sym->kind != SymbolKind::Function) {
            report_error(line, column,
                         "'" + call.callee + "' is not a function");
            return TypeKind::Error;
        }

        if (sym->is_builtin && sym->name == "print") {
            check_builtin_print_call(call, arg_types, line, column);
            return sym->type;
        }

        check_call_arguments(call, *sym, arg_types, line, column);
        return sym->type;
    }

    const Program& program_;
    SymbolTable symbols_;
    TypeKind current_return_type_{TypeKind::Error};
    std::vector<Diagnostic> diagnostics_;
    std::unordered_map<const Expr*, TypeKind> expr_types_;
};

}  // namespace

SymbolTable::SymbolTable() { enter_scope(); }

void SymbolTable::enter_scope() { scopes_.emplace_back(); }

void SymbolTable::exit_scope() noexcept {
    if (scopes_.size() > 1) {
        scopes_.pop_back();
    }
}

bool SymbolTable::declare(const Symbol& symbol) {
    auto& current = scopes_.back();
    const auto [it, inserted] = current.try_emplace(symbol.name, symbol);
    (void)it;
    return inserted;
}

const Symbol* SymbolTable::lookup(std::string_view name) const noexcept {
    for (const auto& scope : std::ranges::reverse_view(scopes_)) {
        const auto found = scope.find(name);
        if (found != scope.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

const Symbol* SymbolTable::lookup_current_scope(
    std::string_view name) const noexcept {
    const auto& current = scopes_.back();
    const auto found = current.find(name);
    if (found != current.end()) {
        return &found->second;
    }
    return nullptr;
}

std::size_t SymbolTable::depth() const noexcept { return scopes_.size(); }

std::optional<TypeKind> SemaResult::type_of(const Expr* expr) const noexcept {
    const auto it = expr_types.find(expr);
    if (it == expr_types.end()) {
        return std::nullopt;
    }
    return it->second;
}

SemanticAnalyzer::SemanticAnalyzer(const Program& program) noexcept
    : program_(&program) {}

SemaResult SemanticAnalyzer::analyze() const {
    SemaImpl impl(*program_);
    return impl.analyze();
}

std::string_view type_name(TypeKind type) noexcept {
    switch (type) {
        case TypeKind::Int:
            return "int";
        case TypeKind::Float:
            return "float";
        case TypeKind::Error:
            return "<error>";
    }
    return "<unknown>";
}

std::optional<TypeKind> parse_type_name(std::string_view name) noexcept {
    if (name == "int") {
        return TypeKind::Int;
    }
    if (name == "float") {
        return TypeKind::Float;
    }
    return std::nullopt;
}

}  // namespace minicc
