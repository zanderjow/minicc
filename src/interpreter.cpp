#include "minicc/interpreter.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <ostream>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "minicc/ast.h"
#include "minicc/detail/utils.h"
#include "minicc/diagnostic.h"
#include "minicc/sema.h"

namespace minicc {

namespace {

struct VariableSlot {
    TypeKind declared_type{TypeKind::Int};
    Value value;
};

using ScopeMap =
    std::unordered_map<std::string, VariableSlot,
                       detail::TransparentStringHash, std::equal_to<>>;

struct CallFrame {
    std::string_view function_name;
    std::vector<ScopeMap> blocks;
};

class Environment {
public:
    void push_frame(std::string_view function_name) {
        CallFrame frame;
        frame.function_name = function_name;
        frame.blocks.emplace_back();
        call_stack_.push_back(std::move(frame));
    }

    void pop_frame() noexcept {
        if (!call_stack_.empty()) {
            call_stack_.pop_back();
        }
    }

    void push_block() {
        if (!call_stack_.empty()) {
            call_stack_.back().blocks.emplace_back();
        }
    }

    void pop_block() noexcept {
        if (!call_stack_.empty() && call_stack_.back().blocks.size() > 1) {
            call_stack_.back().blocks.pop_back();
        }
    }

    [[nodiscard]] bool declare(std::string name, TypeKind declared_type,
                               Value value) {
        ScopeMap& target =
            call_stack_.empty() ? globals_ : call_stack_.back().blocks.back();
        const auto [it, inserted] = target.try_emplace(
            std::move(name), VariableSlot{.declared_type = declared_type,
                                          .value = std::move(value)});
        (void)it;
        return inserted;
    }

    [[nodiscard]] VariableSlot* lookup(std::string_view name) noexcept {
        if (!call_stack_.empty()) {
            auto& blocks = call_stack_.back().blocks;
            for (auto& block : std::ranges::reverse_view(blocks)) {
                const auto found = block.find(name);
                if (found != block.end()) {
                    return &found->second;
                }
            }
        }
        const auto global_found = globals_.find(name);
        if (global_found != globals_.end()) {
            return &global_found->second;
        }
        return nullptr;
    }

    [[nodiscard]] std::size_t call_depth() const noexcept {
        return call_stack_.size();
    }

private:
    ScopeMap globals_;
    std::vector<CallFrame> call_stack_;
};

class CallFrameGuard {
public:
    CallFrameGuard(Environment& env, std::string_view function_name)
        : env_(env) {
        env_.push_frame(function_name);
    }

    ~CallFrameGuard() noexcept { env_.pop_frame(); }

    CallFrameGuard(const CallFrameGuard&) = delete;
    CallFrameGuard& operator=(const CallFrameGuard&) = delete;
    CallFrameGuard(CallFrameGuard&&) = delete;
    CallFrameGuard& operator=(CallFrameGuard&&) = delete;

private:
    Environment& env_;
};

class BlockScopeGuard {
public:
    explicit BlockScopeGuard(Environment& env) : env_(env) {
        env_.push_block();
    }

    ~BlockScopeGuard() noexcept { env_.pop_block(); }

    BlockScopeGuard(const BlockScopeGuard&) = delete;
    BlockScopeGuard& operator=(const BlockScopeGuard&) = delete;
    BlockScopeGuard(BlockScopeGuard&&) = delete;
    BlockScopeGuard& operator=(BlockScopeGuard&&) = delete;

private:
    Environment& env_;
};

enum class ControlFlow : std::uint8_t {
    Normal,
    Return,
    Break,
    Continue,
    Error,
};

struct EvalResult {
    std::optional<Value> value;
    std::optional<Diagnostic> error;

    [[nodiscard]] bool ok() const noexcept {
        return !error.has_value() && value.has_value();
    }

    [[nodiscard]] static EvalResult from_value(Value val) noexcept {
        return EvalResult{.value = std::move(val), .error = std::nullopt};
    }

    [[nodiscard]] static EvalResult from_error(Diagnostic diag) {
        return EvalResult{.value = std::nullopt, .error = std::move(diag)};
    }
};

struct ExecResult {
    ControlFlow flow{ControlFlow::Normal};
    Value value;
    int line{0};
    int column{0};
    std::optional<Diagnostic> error;

    [[nodiscard]] static ExecResult normal() noexcept {
        return ExecResult{.flow = ControlFlow::Normal,
                          .value = {},
                          .line = 0,
                          .column = 0,
                          .error = std::nullopt};
    }

    [[nodiscard]] static ExecResult returned(Value val, int line,
                                             int column) noexcept {
        return ExecResult{.flow = ControlFlow::Return,
                          .value = std::move(val),
                          .line = line,
                          .column = column,
                          .error = std::nullopt};
    }

    [[nodiscard]] static ExecResult broke(int line, int column) noexcept {
        return ExecResult{.flow = ControlFlow::Break,
                          .value = {},
                          .line = line,
                          .column = column,
                          .error = std::nullopt};
    }

    [[nodiscard]] static ExecResult continued(int line, int column) noexcept {
        return ExecResult{.flow = ControlFlow::Continue,
                          .value = {},
                          .line = line,
                          .column = column,
                          .error = std::nullopt};
    }

    [[nodiscard]] static ExecResult failed(Diagnostic diag) {
        return ExecResult{.flow = ControlFlow::Error,
                          .value = {},
                          .line = 0,
                          .column = 0,
                          .error = std::move(diag)};
    }
};

[[nodiscard]] Diagnostic make_runtime_error(int line, int column,
                                            std::string message) {
    return Diagnostic{
        .kind = DiagnosticKind::Runtime,
        .line = line,
        .column = column,
        .message = std::move(message),
    };
}

[[nodiscard]] bool is_scalar_value(const Value& value) noexcept {
    return value.is_int() || value.is_float() || value.is_bool();
}

[[nodiscard]] bool is_integral_value(const Value& value) noexcept {
    return value.is_int() || value.is_bool();
}

[[nodiscard]] BinaryOp compound_assign_binary_op(AssignOp op) noexcept {
    switch (op) {
        case AssignOp::AddAssign:
            return BinaryOp::Add;
        case AssignOp::SubAssign:
            return BinaryOp::Sub;
        case AssignOp::MulAssign:
            return BinaryOp::Mul;
        case AssignOp::DivAssign:
            return BinaryOp::Div;
        case AssignOp::ModAssign:
            return BinaryOp::Mod;
        case AssignOp::Assign:
            break;
    }
    return BinaryOp::Add;
}

[[nodiscard]] Value default_value_for(TypeKind type) noexcept {
    switch (type) {
        case TypeKind::Float:
            return Value{.data = 0.0};
        case TypeKind::Bool:
            return Value{.data = false};
        case TypeKind::Void:
            return Value{.data = std::monostate{}};
        default:
            return Value{.data = std::int64_t{0}};
    }
}

[[nodiscard]] EvalResult coerce_value(TypeKind target, const Value& value,
                                      int line, int column) {
    if (target == TypeKind::Void) {
        if (value.is_void()) {
            return EvalResult::from_value(Value{.data = std::monostate{}});
        }
        return EvalResult::from_error(make_runtime_error(
            line, column, "void function should not return a value"));
    }
    if (target == TypeKind::Bool) {
        if (is_scalar_value(value)) {
            return EvalResult::from_value(Value{.data = value.is_truthy()});
        }
        return EvalResult::from_error(make_runtime_error(
            line, column,
            "cannot convert '" + std::string(type_name(value.type())) +
                "' value to 'bool'"));
    }
    if (target == TypeKind::Int) {
        if (value.is_int() || value.is_bool()) {
            return EvalResult::from_value(Value{.data = value.as_int()});
        }
        if (value.is_float()) {
            return EvalResult::from_error(make_runtime_error(
                line, column, "cannot narrow 'float' value to 'int'"));
        }
        return EvalResult::from_error(make_runtime_error(
            line, column,
            "cannot convert '" + std::string(type_name(value.type())) +
                "' value to 'int'"));
    }
    if (target == TypeKind::Float) {
        if (is_scalar_value(value)) {
            return EvalResult::from_value(Value{.data = value.as_double()});
        }
        return EvalResult::from_error(make_runtime_error(
            line, column,
            "cannot convert '" + std::string(type_name(value.type())) +
                "' value to 'float'"));
    }
    return EvalResult::from_error(
        make_runtime_error(line, column, "invalid target type"));
}

[[nodiscard]] bool add_overflows(std::int64_t lhs, std::int64_t rhs) noexcept {
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    return (rhs > 0 && lhs > kMax - rhs) || (rhs < 0 && lhs < kMin - rhs);
}

[[nodiscard]] bool sub_overflows(std::int64_t lhs, std::int64_t rhs) noexcept {
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    return (rhs < 0 && lhs > kMax + rhs) || (rhs > 0 && lhs < kMin + rhs);
}

[[nodiscard]] bool mul_overflows(std::int64_t lhs, std::int64_t rhs) noexcept {
    if (lhs == 0 || rhs == 0) {
        return false;
    }
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    if (lhs == -1 && rhs == kMin) {
        return true;
    }
    if (rhs == -1 && lhs == kMin) {
        return true;
    }
    if (lhs > 0) {
        if (rhs > 0) {
            return lhs > kMax / rhs;
        }
        return rhs < kMin / lhs;
    }
    if (rhs > 0) {
        return lhs < kMin / rhs;
    }
    return lhs < kMax / rhs;
}

[[nodiscard]] EvalResult eval_int_arithmetic(BinaryOp op, std::int64_t lhs,
                                             std::int64_t rhs, int line,
                                             int column) {
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    switch (op) {
        case BinaryOp::Add:
            if (add_overflows(lhs, rhs)) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "integer overflow"));
            }
            return EvalResult::from_value(Value{.data = lhs + rhs});
        case BinaryOp::Sub:
            if (sub_overflows(lhs, rhs)) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "integer overflow"));
            }
            return EvalResult::from_value(Value{.data = lhs - rhs});
        case BinaryOp::Mul:
            if (mul_overflows(lhs, rhs)) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "integer overflow"));
            }
            return EvalResult::from_value(Value{.data = lhs * rhs});
        case BinaryOp::Div:
            if (rhs == 0) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "division by zero"));
            }
            if (lhs == kMin && rhs == -1) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "integer overflow"));
            }
            return EvalResult::from_value(Value{.data = lhs / rhs});
        case BinaryOp::Mod:
            if (rhs == 0) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "division by zero"));
            }
            if (lhs == kMin && rhs == -1) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "integer overflow"));
            }
            return EvalResult::from_value(Value{.data = lhs % rhs});
        default:
            return EvalResult::from_error(
                make_runtime_error(line, column, "unsupported binary operator"));
    }
}

[[nodiscard]] EvalResult eval_float_arithmetic(BinaryOp op, double lhs,
                                               double rhs, int line,
                                               int column) {
    switch (op) {
        case BinaryOp::Add:
            return EvalResult::from_value(Value{.data = lhs + rhs});
        case BinaryOp::Sub:
            return EvalResult::from_value(Value{.data = lhs - rhs});
        case BinaryOp::Mul:
            return EvalResult::from_value(Value{.data = lhs * rhs});
        case BinaryOp::Div:
            if (rhs == 0.0) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "division by zero"));
            }
            return EvalResult::from_value(Value{.data = lhs / rhs});
        default:
            return EvalResult::from_error(
                make_runtime_error(line, column, "unsupported binary operator"));
    }
}

template <typename T>
[[nodiscard]] EvalResult eval_relational(BinaryOp op, T lhs, T rhs, int line,
                                         int column) {
    bool result = false;
    switch (op) {
        case BinaryOp::Equal:
            result = (lhs == rhs);
            break;
        case BinaryOp::NotEqual:
            result = (lhs != rhs);
            break;
        case BinaryOp::Less:
            result = (lhs < rhs);
            break;
        case BinaryOp::LessEqual:
            result = (lhs <= rhs);
            break;
        case BinaryOp::Greater:
            result = (lhs > rhs);
            break;
        case BinaryOp::GreaterEqual:
            result = (lhs >= rhs);
            break;
        default:
            return EvalResult::from_error(make_runtime_error(
                line, column, "unsupported relational operator"));
    }
    return EvalResult::from_value(Value{.data = result});
}

[[nodiscard]] EvalResult eval_binary_values(BinaryOp op, const Value& lhs,
                                            const Value& rhs, int line,
                                            int column) {
    if (op == BinaryOp::Mod) {
        if (!is_integral_value(lhs) || !is_integral_value(rhs)) {
            return EvalResult::from_error(make_runtime_error(
                line, column, "modulo operator requires integral operands"));
        }
        return eval_int_arithmetic(BinaryOp::Mod, lhs.as_int(), rhs.as_int(),
                                   line, column);
    }

    if (!is_scalar_value(lhs) || !is_scalar_value(rhs)) {
        return EvalResult::from_error(make_runtime_error(
            line, column, "invalid operand types for binary operator"));
    }

    const bool use_float = lhs.is_float() || rhs.is_float();
    switch (op) {
        case BinaryOp::Add:
        case BinaryOp::Sub:
        case BinaryOp::Mul:
        case BinaryOp::Div:
            if (use_float) {
                return eval_float_arithmetic(op, lhs.as_double(),
                                             rhs.as_double(), line, column);
            }
            return eval_int_arithmetic(op, lhs.as_int(), rhs.as_int(), line,
                                       column);
        case BinaryOp::Equal:
        case BinaryOp::NotEqual:
        case BinaryOp::Less:
        case BinaryOp::LessEqual:
        case BinaryOp::Greater:
        case BinaryOp::GreaterEqual:
            if (use_float) {
                return eval_relational(op, lhs.as_double(), rhs.as_double(),
                                       line, column);
            }
            return eval_relational(op, lhs.as_int(), rhs.as_int(), line,
                                   column);
        case BinaryOp::Mod:
        case BinaryOp::LogicalAnd:
        case BinaryOp::LogicalOr:
            break;
    }
    return EvalResult::from_error(
        make_runtime_error(line, column, "unsupported binary operator"));
}

class InterpreterImpl {
public:
    InterpreterImpl(const Program& program,
                    InterpreterOptions options) noexcept
        : program_(program), options_(options) {}

    [[nodiscard]] RunResult run() {
        register_functions();

        for (const auto& decl : program_.declarations) {
            if (const auto* var = std::get_if<VarDecl>(&decl); var != nullptr) {
                const ExecResult init_res = exec_var_decl(*var);
                if (init_res.flow == ControlFlow::Error) {
                    return make_failed_result(*init_res.error);
                }
            }
        }

        const auto main_it = functions_.find("main");
        if (main_it == functions_.end()) {
            return make_failed_result(
                make_runtime_error(0, 0, "entry function 'main' not found"));
        }

        const FunctionDecl* main_fn = main_it->second;
        if (!main_fn->params.empty()) {
            return make_failed_result(make_runtime_error(
                main_fn->line, main_fn->column,
                "entry function 'main' must take no parameters"));
        }

        const EvalResult res =
            invoke_function(*main_fn, {}, main_fn->line, main_fn->column);
        if (!res.ok()) {
            return make_failed_result(*res.error);
        }

        RunResult out;
        out.return_value = res.value;
        return out;
    }

private:
    [[nodiscard]] static RunResult make_failed_result(Diagnostic diag) {
        RunResult result;
        result.diagnostics.push_back(std::move(diag));
        return result;
    }

    [[nodiscard]] std::optional<Diagnostic> consume_step(int line, int column) {
        if (options_.max_steps == 0) {
            return std::nullopt;
        }
        ++steps_;
        if (steps_ > options_.max_steps) {
            return make_runtime_error(line, column,
                                      "execution step limit exceeded");
        }
        return std::nullopt;
    }

    void register_functions() {
        for (const auto& decl : program_.declarations) {
            if (const auto* fn = std::get_if<FunctionDecl>(&decl);
                fn != nullptr) {
                functions_.try_emplace(fn->name, fn);
            }
        }
    }

    [[nodiscard]] ExecResult exec_var_decl(const VarDecl& var) {
        if (auto limit_err = consume_step(var.line, var.column);
            limit_err.has_value()) {
            return ExecResult::failed(std::move(*limit_err));
        }

        const auto var_type = parse_type_name(var.type_name);
        if (!var_type.has_value() || *var_type == TypeKind::Void) {
            return ExecResult::failed(make_runtime_error(
                var.line, var.column, "invalid variable type '" + var.type_name + "'"));
        }

        Value init_val = default_value_for(*var_type);
        if (var.initializer != nullptr) {
            const EvalResult eval_res = eval_expr(*var.initializer);
            if (!eval_res.ok()) {
                return ExecResult::failed(*eval_res.error);
            }
            const EvalResult coerced =
                coerce_value(*var_type, *eval_res.value, var.initializer->line,
                             var.initializer->column);
            if (!coerced.ok()) {
                return ExecResult::failed(*coerced.error);
            }
            init_val = *coerced.value;
        }

        if (!env_.declare(var.name, *var_type, init_val)) {
            return ExecResult::failed(make_runtime_error(
                var.line, var.column, "redefinition of '" + var.name + "'"));
        }
        return ExecResult::normal();
    }

    [[nodiscard]] ExecResult exec_stmt(const Stmt& stmt) {
        if (auto limit_err = consume_step(stmt.line, stmt.column);
            limit_err.has_value()) {
            return ExecResult::failed(std::move(*limit_err));
        }

        return std::visit(
            detail::Overloaded{
                [&](const BlockStmt& block) { return exec_block_stmt(block); },
                [&](const IfStmt& if_stmt) { return exec_if_stmt(if_stmt); },
                [&](const WhileStmt& while_stmt) {
                    return exec_while_stmt(while_stmt, stmt.line, stmt.column);
                },
                [&](const ForStmt& for_stmt) {
                    return exec_for_stmt(for_stmt, stmt.line, stmt.column);
                },
                [&](const BreakStmt&) {
                    return ExecResult::broke(stmt.line, stmt.column);
                },
                [&](const ContinueStmt&) {
                    return ExecResult::continued(stmt.line, stmt.column);
                },
                [&](const ReturnStmt& ret) {
                    return exec_return_stmt(ret, stmt.line, stmt.column);
                },
                [&](const ExprStmt& expr_stmt) {
                    return exec_expr_stmt(expr_stmt);
                },
                [&](const VarDecl& var) { return exec_var_decl(var); },
            },
            stmt.node);
    }

    [[nodiscard]] ExecResult exec_block_stmt(const BlockStmt& block) {
        const BlockScopeGuard guard(env_);
        return exec_stmt_list(block.statements);
    }

    [[nodiscard]] ExecResult exec_stmt_list(
        const std::vector<StmtPtr>& statements) {
        for (const auto& child : statements) {
            if (child == nullptr) {
                continue;
            }
            const ExecResult res = exec_stmt(*child);
            if (res.flow != ControlFlow::Normal) {
                return res;
            }
        }
        return ExecResult::normal();
    }

    [[nodiscard]] ExecResult exec_if_stmt(const IfStmt& if_stmt) {
        if (if_stmt.condition == nullptr) {
            return ExecResult::normal();
        }
        const EvalResult cond_res = eval_expr(*if_stmt.condition);
        if (!cond_res.ok()) {
            return ExecResult::failed(*cond_res.error);
        }
        if (cond_res.value->is_truthy()) {
            return if_stmt.then_branch != nullptr
                       ? exec_stmt(*if_stmt.then_branch)
                       : ExecResult::normal();
        }
        if (if_stmt.else_branch != nullptr) {
            return exec_stmt(*if_stmt.else_branch);
        }
        return ExecResult::normal();
    }

    [[nodiscard]] ExecResult exec_while_stmt(const WhileStmt& while_stmt,
                                             int line, int column) {
        if (while_stmt.condition == nullptr) {
            return ExecResult::normal();
        }
        while (true) {
            if (auto limit_err = consume_step(line, column);
                limit_err.has_value()) {
                return ExecResult::failed(std::move(*limit_err));
            }
            const EvalResult cond_res = eval_expr(*while_stmt.condition);
            if (!cond_res.ok()) {
                return ExecResult::failed(*cond_res.error);
            }
            if (!cond_res.value->is_truthy()) {
                break;
            }
            if (while_stmt.body != nullptr) {
                const ExecResult body_res = exec_stmt(*while_stmt.body);
                if (body_res.flow == ControlFlow::Break) {
                    break;
                }
                if (body_res.flow == ControlFlow::Continue) {
                    continue;
                }
                if (body_res.flow != ControlFlow::Normal) {
                    return body_res;
                }
            }
        }
        return ExecResult::normal();
    }

    [[nodiscard]] ExecResult exec_for_stmt(const ForStmt& for_stmt, int line,
                                           int column) {
        const BlockScopeGuard guard(env_);
        const ExecResult init_res = exec_stmt_list(for_stmt.init);
        if (init_res.flow != ControlFlow::Normal) {
            return init_res;
        }

        while (true) {
            if (auto limit_err = consume_step(line, column);
                limit_err.has_value()) {
                return ExecResult::failed(std::move(*limit_err));
            }
            if (for_stmt.condition != nullptr) {
                const EvalResult cond_res = eval_expr(*for_stmt.condition);
                if (!cond_res.ok()) {
                    return ExecResult::failed(*cond_res.error);
                }
                if (!cond_res.value->is_truthy()) {
                    break;
                }
            }
            if (for_stmt.body != nullptr) {
                const ExecResult body_res = exec_stmt(*for_stmt.body);
                if (body_res.flow == ControlFlow::Break) {
                    break;
                }
                if (body_res.flow == ControlFlow::Return ||
                    body_res.flow == ControlFlow::Error) {
                    return body_res;
                }
            }
            if (for_stmt.step != nullptr) {
                const EvalResult step_res = eval_expr(*for_stmt.step);
                if (!step_res.ok()) {
                    return ExecResult::failed(*step_res.error);
                }
            }
        }
        return ExecResult::normal();
    }

    [[nodiscard]] ExecResult exec_return_stmt(const ReturnStmt& ret, int line,
                                              int column) {
        if (ret.value == nullptr) {
            return ExecResult::returned(Value{.data = std::monostate{}}, line,
                                        column);
        }
        const EvalResult val_res = eval_expr(*ret.value);
        if (!val_res.ok()) {
            return ExecResult::failed(*val_res.error);
        }
        return ExecResult::returned(*val_res.value, line, column);
    }

    [[nodiscard]] ExecResult exec_expr_stmt(const ExprStmt& expr_stmt) {
        if (expr_stmt.expression == nullptr) {
            return ExecResult::normal();
        }
        const EvalResult res = eval_expr(*expr_stmt.expression);
        if (!res.ok()) {
            return ExecResult::failed(*res.error);
        }
        return ExecResult::normal();
    }

    [[nodiscard]] EvalResult eval_expr(const Expr& expr) {
        return std::visit(
            detail::Overloaded{
                [&](const LiteralExpr& lit) { return eval_literal_expr(lit); },
                [&](const VarExpr& var) {
                    return eval_var_expr(var, expr.line, expr.column);
                },
                [&](const UnaryExpr& unary) {
                    return eval_unary_expr(unary, expr.line, expr.column);
                },
                [&](const BinaryExpr& binary) {
                    return eval_binary_expr(binary, expr.line, expr.column);
                },
                [&](const AssignExpr& assign) {
                    return eval_assign_expr(assign, expr.line, expr.column);
                },
                [&](const CallExpr& call) {
                    return eval_call_expr(call, expr.line, expr.column);
                },
            },
            expr.node);
    }

    [[nodiscard]] static EvalResult eval_literal_expr(const LiteralExpr& lit) {
        return EvalResult::from_value(std::visit(
            [](const auto& val) { return Value{.data = val}; }, lit.value));
    }

    [[nodiscard]] EvalResult eval_var_expr(const VarExpr& var, int line,
                                           int column) {
        const VariableSlot* slot = env_.lookup(var.name);
        if (slot == nullptr) {
            return EvalResult::from_error(make_runtime_error(
                line, column, "use of undeclared identifier '" + var.name + "'"));
        }
        return EvalResult::from_value(slot->value);
    }

    [[nodiscard]] EvalResult eval_update_expr(const UnaryExpr& unary, int line,
                                              int column) {
        const auto* target_var = std::get_if<VarExpr>(&unary.operand->node);
        if (target_var == nullptr) {
            return EvalResult::from_error(make_runtime_error(
                unary.operand->line, unary.operand->column,
                "expression is not assignable"));
        }
        VariableSlot* slot = env_.lookup(target_var->name);
        if (slot == nullptr) {
            return EvalResult::from_error(make_runtime_error(
                unary.operand->line, unary.operand->column,
                "use of undeclared identifier '" + target_var->name + "'"));
        }

        const bool is_inc = unary.op == UnaryOp::PreIncrement ||
                            unary.op == UnaryOp::PostIncrement;
        const bool is_prefix = unary.op == UnaryOp::PreIncrement ||
                               unary.op == UnaryOp::PreDecrement;

        if (slot->declared_type == TypeKind::Int) {
            const std::int64_t old_val = slot->value.as_int();
            const std::int64_t delta = is_inc ? 1 : -1;
            if (add_overflows(old_val, delta)) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "integer overflow"));
            }
            const std::int64_t new_val = old_val + delta;
            slot->value = Value{.data = new_val};
            return EvalResult::from_value(
                Value{.data = is_prefix ? new_val : old_val});
        }

        if (slot->declared_type == TypeKind::Float) {
            const double old_val = slot->value.as_double();
            const double new_val = is_inc ? (old_val + 1.0) : (old_val - 1.0);
            slot->value = Value{.data = new_val};
            return EvalResult::from_value(
                Value{.data = is_prefix ? new_val : old_val});
        }

        return EvalResult::from_error(make_runtime_error(
            line, column,
            "invalid operand type '" +
                std::string(type_name(slot->declared_type)) +
                "' for unary '" + std::string(unary_op_symbol(unary.op)) +
                "'"));
    }

    [[nodiscard]] EvalResult eval_unary_expr(const UnaryExpr& unary, int line,
                                             int column) {
        if (unary.operand == nullptr) {
            return EvalResult::from_error(
                make_runtime_error(line, column, "missing unary operand"));
        }
        if (unary.op == UnaryOp::PreIncrement ||
            unary.op == UnaryOp::PreDecrement ||
            unary.op == UnaryOp::PostIncrement ||
            unary.op == UnaryOp::PostDecrement) {
            return eval_update_expr(unary, line, column);
        }

        EvalResult operand_res = eval_expr(*unary.operand);
        if (!operand_res.ok()) {
            return operand_res;
        }
        const Value val = *operand_res.value;
        if (!is_scalar_value(val)) {
            return EvalResult::from_error(make_runtime_error(
                line, column, "invalid operand type for unary operator"));
        }
        if (unary.op == UnaryOp::LogicalNot) {
            return EvalResult::from_value(Value{.data = !val.is_truthy()});
        }
        if (val.is_float()) {
            return EvalResult::from_value(Value{.data = -val.as_double()});
        }
        const std::int64_t raw = val.as_int();
        if (raw == std::numeric_limits<std::int64_t>::min()) {
            return EvalResult::from_error(
                make_runtime_error(line, column, "integer overflow"));
        }
        return EvalResult::from_value(Value{.data = -raw});
    }

    [[nodiscard]] EvalResult eval_logical_binary(const BinaryExpr& binary) {
        EvalResult lhs_res = eval_expr(*binary.lhs);
        if (!lhs_res.ok()) {
            return lhs_res;
        }
        const bool lhs_truth = lhs_res.value->is_truthy();
        if (binary.op == BinaryOp::LogicalAnd && !lhs_truth) {
            return EvalResult::from_value(Value{.data = false});
        }
        if (binary.op == BinaryOp::LogicalOr && lhs_truth) {
            return EvalResult::from_value(Value{.data = true});
        }
        EvalResult rhs_res = eval_expr(*binary.rhs);
        if (!rhs_res.ok()) {
            return rhs_res;
        }
        return EvalResult::from_value(Value{.data = rhs_res.value->is_truthy()});
    }

    [[nodiscard]] EvalResult eval_binary_expr(const BinaryExpr& binary,
                                              int line, int column) {
        if (binary.lhs == nullptr || binary.rhs == nullptr) {
            return EvalResult::from_error(
                make_runtime_error(line, column, "missing binary operand"));
        }
        if (binary.op == BinaryOp::LogicalAnd ||
            binary.op == BinaryOp::LogicalOr) {
            return eval_logical_binary(binary);
        }

        EvalResult lhs_res = eval_expr(*binary.lhs);
        if (!lhs_res.ok()) {
            return lhs_res;
        }
        EvalResult rhs_res = eval_expr(*binary.rhs);
        if (!rhs_res.ok()) {
            return rhs_res;
        }

        return eval_binary_values(binary.op, *lhs_res.value, *rhs_res.value,
                                  line, column);
    }

    [[nodiscard]] EvalResult eval_assign_expr(const AssignExpr& assign,
                                              int line, int column) {
        if (assign.target == nullptr || assign.value == nullptr) {
            return EvalResult::from_error(
                make_runtime_error(line, column, "invalid assignment"));
        }
        const auto* target_var = std::get_if<VarExpr>(&assign.target->node);
        if (target_var == nullptr) {
            return EvalResult::from_error(make_runtime_error(
                assign.target->line, assign.target->column,
                "expression is not assignable"));
        }

        EvalResult rhs_res = eval_expr(*assign.value);
        if (!rhs_res.ok()) {
            return rhs_res;
        }

        VariableSlot* slot = env_.lookup(target_var->name);
        if (slot == nullptr) {
            return EvalResult::from_error(make_runtime_error(
                assign.target->line, assign.target->column,
                "use of undeclared identifier '" + target_var->name + "'"));
        }

        Value computed = *rhs_res.value;
        if (assign.op != AssignOp::Assign) {
            const BinaryOp bin_op = compound_assign_binary_op(assign.op);
            EvalResult bin_res = eval_binary_values(bin_op, slot->value,
                                                    computed, line, column);
            if (!bin_res.ok()) {
                return bin_res;
            }
            computed = std::move(*bin_res.value);
        }

        EvalResult coerced =
            coerce_value(slot->declared_type, computed, line, column);
        if (!coerced.ok()) {
            return coerced;
        }
        slot->value = std::move(*coerced.value);
        return EvalResult::from_value(slot->value);
    }

    [[nodiscard]] EvalResult eval_call_expr(const CallExpr& call, int line,
                                            int column) {
        std::vector<Value> arg_values;
        arg_values.reserve(call.arguments.size());
        for (const auto& arg : call.arguments) {
            if (arg == nullptr) {
                return EvalResult::from_error(
                    make_runtime_error(line, column, "invalid call argument"));
            }
            const EvalResult arg_res = eval_expr(*arg);
            if (!arg_res.ok()) {
                return arg_res;
            }
            arg_values.push_back(*arg_res.value);
        }

        if (call.callee == "print") {
            if (arg_values.empty()) {
                return EvalResult::from_error(make_runtime_error(
                    line, column,
                    "function 'print' expects at least 1 argument(s), but got "
                    "0"));
            }
            for (const auto& arg_val : arg_values) {
                if (arg_val.is_void()) {
                    return EvalResult::from_error(make_runtime_error(
                        line, column,
                        "builtin 'print' cannot print value of type 'void'"));
                }
            }
            if (options_.output != nullptr) {
                for (std::size_t idx = 0; idx < arg_values.size(); ++idx) {
                    if (idx > 0) {
                        *options_.output << ' ';
                    }
                    *options_.output << format_value(arg_values[idx]);
                }
                *options_.output << '\n';
            }
            return EvalResult::from_value(Value{.data = std::int64_t{0}});
        }

        const auto fn_it = functions_.find(call.callee);
        if (fn_it == functions_.end()) {
            return EvalResult::from_error(make_runtime_error(
                line, column,
                "call to undeclared function '" + call.callee + "'"));
        }

        return invoke_function(*fn_it->second, arg_values, line, column);
    }

    [[nodiscard]] EvalResult invoke_function(const FunctionDecl& fn,
                                             const std::vector<Value>& args,
                                             int call_line, int call_column) {
        if (auto limit_err = consume_step(call_line, call_column);
            limit_err.has_value()) {
            return EvalResult::from_error(std::move(*limit_err));
        }

        if (args.size() != fn.params.size()) {
            return EvalResult::from_error(make_runtime_error(
                call_line, call_column,
                "function '" + fn.name + "' expects " +
                    std::to_string(fn.params.size()) +
                    " argument(s), but got " + std::to_string(args.size())));
        }

        if (env_.call_depth() >= options_.max_call_depth) {
            return EvalResult::from_error(make_runtime_error(
                call_line, call_column, "maximum call stack depth exceeded"));
        }

        const auto ret_type = parse_type_name(fn.return_type);
        if (!ret_type.has_value()) {
            return EvalResult::from_error(make_runtime_error(
                fn.line, fn.column, "unknown return type '" + fn.return_type + "'"));
        }

        const CallFrameGuard frame_guard(env_, fn.name);
        for (std::size_t idx = 0; idx < fn.params.size(); ++idx) {
            const auto& param = fn.params[idx];
            const auto param_type = parse_type_name(param.type_name);
            if (!param_type.has_value()) {
                return EvalResult::from_error(make_runtime_error(
                    param.line, param.column,
                    "unknown parameter type '" + param.type_name + "'"));
            }
            EvalResult coerced =
                coerce_value(*param_type, args[idx], call_line, call_column);
            if (!coerced.ok()) {
                return coerced;
            }
            if (!env_.declare(param.name, *param_type, *coerced.value)) {
                return EvalResult::from_error(make_runtime_error(
                    param.line, param.column,
                    "redefinition of parameter '" + param.name + "'"));
            }
        }

        ExecResult body_res = ExecResult::normal();
        if (fn.body != nullptr) {
            if (const auto* block = std::get_if<BlockStmt>(&fn.body->node);
                block != nullptr) {
                body_res = exec_stmt_list(block->statements);
            } else {
                body_res = exec_stmt(*fn.body);
            }
        }

        if (body_res.flow == ControlFlow::Error) {
            return EvalResult::from_error(*body_res.error);
        }
        if (body_res.flow == ControlFlow::Break) {
            return EvalResult::from_error(make_runtime_error(
                body_res.line, body_res.column,
                "break statement not within a loop"));
        }
        if (body_res.flow == ControlFlow::Continue) {
            return EvalResult::from_error(make_runtime_error(
                body_res.line, body_res.column,
                "continue statement not within a loop"));
        }
        if (body_res.flow == ControlFlow::Return) {
            if (*ret_type != TypeKind::Void && body_res.value.is_void()) {
                return EvalResult::from_error(make_runtime_error(
                    body_res.line, body_res.column, "missing return value"));
            }
            return coerce_value(*ret_type, body_res.value, body_res.line,
                                body_res.column);
        }

        if (*ret_type == TypeKind::Void) {
            return EvalResult::from_value(Value{.data = std::monostate{}});
        }

        if (fn.name == "main") {
            return EvalResult::from_value(default_value_for(*ret_type));
        }

        return EvalResult::from_error(make_runtime_error(
            fn.line, fn.column,
            "control reaches end of function '" + fn.name +
                "' without return"));
    }

    const Program& program_;
    InterpreterOptions options_;
    Environment env_;
    std::unordered_map<std::string_view, const FunctionDecl*> functions_;
    std::size_t steps_{0};
};

}  // namespace

bool Value::is_void() const noexcept {
    return std::holds_alternative<std::monostate>(data);
}

bool Value::is_int() const noexcept {
    return std::holds_alternative<std::int64_t>(data);
}

bool Value::is_float() const noexcept {
    return std::holds_alternative<double>(data);
}

bool Value::is_bool() const noexcept {
    return std::holds_alternative<bool>(data);
}

bool Value::is_string() const noexcept {
    return std::holds_alternative<std::string>(data);
}

TypeKind Value::type() const noexcept {
    if (is_int()) {
        return TypeKind::Int;
    }
    if (is_float()) {
        return TypeKind::Float;
    }
    if (is_bool()) {
        return TypeKind::Bool;
    }
    if (is_string()) {
        return TypeKind::String;
    }
    return TypeKind::Void;
}

std::int64_t Value::as_int() const noexcept {
    if (const auto* val = std::get_if<std::int64_t>(&data); val != nullptr) {
        return *val;
    }
    if (const auto* val = std::get_if<bool>(&data); val != nullptr) {
        return *val ? 1 : 0;
    }
    return 0;
}

double Value::as_double() const noexcept {
    if (const auto* val = std::get_if<double>(&data); val != nullptr) {
        return *val;
    }
    if (const auto* val = std::get_if<std::int64_t>(&data); val != nullptr) {
        return static_cast<double>(*val);
    }
    if (const auto* val = std::get_if<bool>(&data); val != nullptr) {
        return *val ? 1.0 : 0.0;
    }
    return 0.0;
}

bool Value::as_bool() const noexcept { return is_truthy(); }

std::string_view Value::as_string() const noexcept {
    if (const auto* val = std::get_if<std::string>(&data); val != nullptr) {
        return *val;
    }
    return {};
}

bool Value::is_truthy() const noexcept {
    if (const auto* val = std::get_if<bool>(&data); val != nullptr) {
        return *val;
    }
    if (const auto* val = std::get_if<std::int64_t>(&data); val != nullptr) {
        return *val != 0;
    }
    if (const auto* val = std::get_if<double>(&data); val != nullptr) {
        return *val != 0.0;
    }
    return false;
}

std::string format_value(const Value& value) {
    if (value.is_void()) {
        return "void";
    }
    if (value.is_bool()) {
        return value.as_bool() ? "true" : "false";
    }
    if (value.is_string()) {
        return std::string(value.as_string());
    }
    if (value.is_int()) {
        return std::to_string(value.as_int());
    }
    double num = value.as_double();
    if (num == 0.0) {
        num = 0.0;  // normalize -0.0 to 0
    }
    std::ostringstream oss;
    oss << num;
    return oss.str();
}

Interpreter::Interpreter(const Program& program,
                         InterpreterOptions options) noexcept
    : program_(&program), options_(options) {}

RunResult Interpreter::run() const {
    InterpreterImpl impl(*program_, options_);
    return impl.run();
}

}  // namespace minicc
