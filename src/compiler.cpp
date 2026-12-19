#include "minicc/compiler.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "minicc/ast.h"
#include "minicc/bytecode.h"
#include "minicc/detail/runtime_ops.h"
#include "minicc/detail/utils.h"
#include "minicc/diagnostic.h"
#include "minicc/interpreter.h"
#include "minicc/sema.h"

namespace minicc {

namespace {

struct FunctionEntry {
    std::uint32_t id{0};
    const FunctionDecl* decl{nullptr};
    TypeKind return_type{TypeKind::Void};
    std::vector<TypeKind> param_types;
};

struct LocalBinding {
    std::uint32_t slot{0};
    TypeKind type{TypeKind::Int};
};

struct LocalScope {
    std::uint32_t saved_next_slot{0};
    std::unordered_map<std::string, LocalBinding, detail::TransparentStringHash,
                       std::equal_to<>>
        bindings;
};

struct ResolvedSlot {
    bool is_global{false};
    std::uint32_t slot{0};
    TypeKind type{TypeKind::Error};
};

struct LoopContext {
    std::vector<std::size_t> break_jumps;
    std::vector<std::size_t> continue_jumps;
};

[[nodiscard]] bool values_equal_exact(const Value& lhs,
                                      const Value& rhs) noexcept {
    if (lhs.type() != rhs.type()) {
        return false;
    }
    if (lhs.is_float()) {
        return std::bit_cast<std::uint64_t>(lhs.as_double()) ==
               std::bit_cast<std::uint64_t>(rhs.as_double());
    }
    return lhs == rhs;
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

[[nodiscard]] std::optional<OpCode> binary_op_to_opcode(BinaryOp op) noexcept {
    switch (op) {
        case BinaryOp::Add:
            return OpCode::Add;
        case BinaryOp::Sub:
            return OpCode::Sub;
        case BinaryOp::Mul:
            return OpCode::Mul;
        case BinaryOp::Div:
            return OpCode::Div;
        case BinaryOp::Mod:
            return OpCode::Mod;
        case BinaryOp::Equal:
            return OpCode::Equal;
        case BinaryOp::NotEqual:
            return OpCode::NotEqual;
        case BinaryOp::Less:
            return OpCode::Less;
        case BinaryOp::LessEqual:
            return OpCode::LessEqual;
        case BinaryOp::Greater:
            return OpCode::Greater;
        case BinaryOp::GreaterEqual:
            return OpCode::GreaterEqual;
        case BinaryOp::LogicalAnd:
        case BinaryOp::LogicalOr:
            return std::nullopt;
    }
    return std::nullopt;
}

[[nodiscard]] TypeKind infer_binary_type(BinaryOp op, TypeKind lhs,
                                         TypeKind rhs) noexcept {
    switch (op) {
        case BinaryOp::Add:
        case BinaryOp::Sub:
        case BinaryOp::Mul:
        case BinaryOp::Div:
            return (lhs == TypeKind::Float || rhs == TypeKind::Float)
                       ? TypeKind::Float
                       : TypeKind::Int;
        case BinaryOp::Mod:
            return TypeKind::Int;
        case BinaryOp::Equal:
        case BinaryOp::NotEqual:
        case BinaryOp::Less:
        case BinaryOp::LessEqual:
        case BinaryOp::Greater:
        case BinaryOp::GreaterEqual:
        case BinaryOp::LogicalAnd:
        case BinaryOp::LogicalOr:
            return TypeKind::Bool;
    }
    return TypeKind::Error;
}

class CompilerImpl {
public:
    explicit CompilerImpl(const Program& program) noexcept
        : program_(program) {}

    [[nodiscard]] CompileResult compile() {
        register_functions();
        compile_top_level_declarations();
        finalize_init_function();

        CompileResult result;
        if (diagnostics_.empty()) {
            result.module = std::move(module_);
        } else {
            result.diagnostics = std::move(diagnostics_);
        }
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

    [[nodiscard]] std::uint32_t add_constant(const Value& value, int line,
                                             int column) {
        for (std::size_t idx = 0; idx < module_.constants.size(); ++idx) {
            if (values_equal_exact(module_.constants[idx], value)) {
                return static_cast<std::uint32_t>(idx);
            }
        }
        if (module_.constants.size() >=
            std::numeric_limits<std::uint32_t>::max()) {
            report_error(line, column, "constant pool limit exceeded");
            return 0;
        }
        const auto index = static_cast<std::uint32_t>(module_.constants.size());
        module_.constants.push_back(value);
        return index;
    }

    void emit(OpCode opcode, std::uint32_t operand, int line, int column) {
        if (current_chunk_ != nullptr) {
            (void)current_chunk_->emit(opcode, operand, line, column);
        }
    }

    [[nodiscard]] std::size_t emit_jump(OpCode opcode, int line, int column) {
        if (current_chunk_ == nullptr) {
            return 0;
        }
        return current_chunk_->emit(opcode, 0, line, column);
    }

    void patch_jump(std::size_t jump_index, int line, int column) {
        if (current_chunk_ == nullptr ||
            jump_index >= current_chunk_->code.size()) {
            return;
        }
        if (current_chunk_->code.size() >
            std::numeric_limits<std::uint32_t>::max()) {
            report_error(line, column, "bytecode jump target out of range");
            return;
        }
        current_chunk_->code[jump_index].operand =
            static_cast<std::uint32_t>(current_chunk_->code.size());
    }

    void emit_const_value(const Value& value, int line, int column) {
        if (value.is_bool()) {
            emit(value.as_bool() ? OpCode::PushTrue : OpCode::PushFalse, 0,
                 line, column);
            return;
        }
        const std::uint32_t const_idx = add_constant(value, line, column);
        emit(OpCode::PushConst, const_idx, line, column);
    }

    void emit_default_value(TypeKind type, int line, int column) {
        emit_const_value(detail::default_value_for(type), line, column);
    }

    void emit_coercion(TypeKind target, TypeKind actual, int line, int column) {
        if (target == TypeKind::Error || actual == TypeKind::Error ||
            target == actual) {
            return;
        }
        switch (target) {
            case TypeKind::Int:
                emit(OpCode::ToInt, 0, line, column);
                break;
            case TypeKind::Float:
                emit(OpCode::ToFloat, 0, line, column);
                break;
            case TypeKind::Bool:
                emit(OpCode::ToBool, 0, line, column);
                break;
            case TypeKind::Void:
            case TypeKind::String:
            case TypeKind::Error:
                break;
        }
    }

    void emit_load(const ResolvedSlot& slot, int line, int column) {
        emit(slot.is_global ? OpCode::LoadGlobal : OpCode::LoadLocal, slot.slot,
             line, column);
    }

    void emit_store(const ResolvedSlot& slot, int line, int column) {
        emit(slot.is_global ? OpCode::StoreGlobal : OpCode::StoreLocal,
             slot.slot, line, column);
    }

    void enter_scope() {
        scopes_.push_back(
            LocalScope{.saved_next_slot = next_slot_, .bindings = {}});
    }

    void exit_scope() noexcept {
        if (!scopes_.empty()) {
            next_slot_ = scopes_.back().saved_next_slot;
            scopes_.pop_back();
        }
    }

    [[nodiscard]] std::optional<ResolvedSlot> resolve_variable(
        std::string_view name) const noexcept {
        for (const auto& scope : std::ranges::reverse_view(scopes_)) {
            const auto found = scope.bindings.find(name);
            if (found != scope.bindings.end()) {
                return ResolvedSlot{.is_global = false,
                                    .slot = found->second.slot,
                                    .type = found->second.type};
            }
        }
        const auto global_found = globals_.find(name);
        if (global_found != globals_.end()) {
            return ResolvedSlot{.is_global = true,
                                .slot = global_found->second.slot,
                                .type = global_found->second.type};
        }
        return std::nullopt;
    }

    void register_functions() {
        for (const auto& decl : program_.declarations) {
            const auto* fn = std::get_if<FunctionDecl>(&decl);
            if (fn == nullptr) {
                continue;
            }
            if (functions_.contains(fn->name)) {
                report_error(fn->line, fn->column,
                             "redefinition of function '" + fn->name + "'");
                continue;
            }
            const auto ret_type =
                parse_type_name(fn->return_type).value_or(TypeKind::Error);
            if (ret_type == TypeKind::Error) {
                report_error(fn->line, fn->column,
                             "unknown return type '" + fn->return_type + "'");
            }

            std::vector<TypeKind> param_types;
            std::vector<std::string> param_names;
            param_types.reserve(fn->params.size());
            param_names.reserve(fn->params.size());
            for (const auto& param : fn->params) {
                const auto param_type =
                    parse_type_name(param.type_name).value_or(TypeKind::Error);
                if (param_type == TypeKind::Error) {
                    report_error(param.line, param.column,
                                 "unknown parameter type '" + param.type_name +
                                     "'");
                }
                param_types.push_back(param_type);
                param_names.push_back(param.name);
            }

            if (module_.functions.size() >=
                std::numeric_limits<std::uint32_t>::max()) {
                report_error(fn->line, fn->column, "function limit exceeded");
                continue;
            }
            const auto func_id =
                static_cast<std::uint32_t>(module_.functions.size());
            FunctionChunk chunk;
            chunk.name = fn->name;
            chunk.return_type = ret_type;
            chunk.param_types = param_types;
            chunk.param_names = std::move(param_names);
            chunk.arity = static_cast<std::uint32_t>(param_types.size());
            chunk.line = fn->line;
            chunk.column = fn->column;
            module_.functions.push_back(std::move(chunk));

            functions_.emplace(fn->name,
                               FunctionEntry{.id = func_id,
                                             .decl = fn,
                                             .return_type = ret_type,
                                             .param_types = std::move(param_types)});
            if (fn->name == "main") {
                module_.main_function_id = func_id;
            }
        }
    }

    void ensure_init_function() {
        if (!module_.init_function.has_value()) {
            FunctionChunk init_chunk;
            init_chunk.name = "<init>";
            init_chunk.return_type = TypeKind::Void;
            init_chunk.line = 1;
            init_chunk.column = 1;
            module_.init_function = std::move(init_chunk);
        }
    }

    void finalize_init_function() {
        if (module_.init_function.has_value()) {
            (void)module_.init_function->emit(OpCode::ReturnVoid, 0, 1, 1);
        }
    }

    void compile_top_level_declarations() {
        for (const auto& decl : program_.declarations) {
            std::visit(
                detail::Overloaded{
                    [&](const FunctionDecl& fn) {
                        const auto it = functions_.find(fn.name);
                        if (it != functions_.end() && it->second.decl == &fn) {
                            compile_function(fn, it->second.id,
                                             it->second.return_type);
                        }
                    },
                    [&](const VarDecl& var) { compile_global_var(var); },
                },
                decl);
        }
    }

    void compile_global_var(const VarDecl& var) {
        const auto var_type =
            parse_type_name(var.type_name).value_or(TypeKind::Error);
        if (var_type == TypeKind::Error || var_type == TypeKind::Void) {
            report_error(var.line, var.column,
                         "invalid variable type '" + var.type_name + "'");
            return;
        }
        if (globals_.contains(var.name) || functions_.contains(var.name)) {
            report_error(var.line, var.column,
                         "redefinition of '" + var.name + "'");
            return;
        }

        ensure_init_function();
        current_chunk_ = &*module_.init_function;
        current_return_type_ = TypeKind::Void;

        if (var.initializer != nullptr) {
            const TypeKind init_type = compile_expr(*var.initializer);
            emit_coercion(var_type, init_type, var.initializer->line,
                          var.initializer->column);
        } else {
            emit_default_value(var_type, var.line, var.column);
        }

        if (module_.globals.size() >=
            std::numeric_limits<std::uint32_t>::max()) {
            report_error(var.line, var.column, "global variable limit exceeded");
            current_chunk_ = nullptr;
            return;
        }
        const auto slot = static_cast<std::uint32_t>(module_.globals.size());
        module_.globals.push_back(
            GlobalInfo{.name = var.name, .type = var_type});
        globals_.emplace(var.name, LocalBinding{.slot = slot, .type = var_type});
        emit(OpCode::StoreGlobal, slot, var.line, var.column);
        current_chunk_ = nullptr;
    }

    void compile_function(const FunctionDecl& fn, std::uint32_t func_id,
                          TypeKind return_type) {
        current_chunk_ = &module_.functions[func_id];
        current_return_type_ = return_type;
        scopes_.clear();
        loop_stack_.clear();
        next_slot_ = 0;
        max_locals_ = 0;

        enter_scope();
        for (const auto& param : fn.params) {
            const auto param_type =
                parse_type_name(param.type_name).value_or(TypeKind::Error);
            const std::uint32_t slot =
                allocate_local_slot(param.line, param.column);
            const auto [it, inserted] = scopes_.back().bindings.try_emplace(
                param.name, LocalBinding{.slot = slot, .type = param_type});
            (void)it;
            if (!inserted) {
                report_error(param.line, param.column,
                             "redefinition of parameter '" + param.name + "'");
            }
        }

        if (fn.body != nullptr) {
            if (const auto* block = std::get_if<BlockStmt>(&fn.body->node);
                block != nullptr) {
                for (const auto& stmt : block->statements) {
                    if (stmt != nullptr) {
                        compile_stmt(*stmt);
                    }
                }
            } else {
                compile_stmt(*fn.body);
            }
        }

        emit_function_epilogue(fn, return_type);
        exit_scope();
        current_chunk_->max_locals = max_locals_;
        current_chunk_ = nullptr;
    }

    void emit_function_epilogue(const FunctionDecl& fn, TypeKind return_type) {
        if (return_type == TypeKind::Void) {
            emit(OpCode::ReturnVoid, 0, fn.line, fn.column);
            return;
        }
        if (fn.name == "main") {
            emit_default_value(return_type, fn.line, fn.column);
            emit(OpCode::Return, 0, fn.line, fn.column);
            return;
        }
        emit(OpCode::MissingReturn, 0, fn.line, fn.column);
    }

    [[nodiscard]] std::uint32_t allocate_local_slot(int line, int column) {
        if (next_slot_ == std::numeric_limits<std::uint32_t>::max()) {
            report_error(line, column, "local variable limit exceeded");
            return 0;
        }
        const std::uint32_t slot = next_slot_++;
        max_locals_ = std::max(max_locals_, next_slot_);
        return slot;
    }

    void compile_stmt(const Stmt& stmt) {
        std::visit(
            detail::Overloaded{
                [&](const BlockStmt& block) { compile_block_stmt(block); },
                [&](const IfStmt& if_stmt) { compile_if_stmt(if_stmt); },
                [&](const WhileStmt& while_stmt) {
                    compile_while_stmt(while_stmt);
                },
                [&](const ForStmt& for_stmt) {
                    compile_for_stmt(for_stmt, stmt.line, stmt.column);
                },
                [&](const BreakStmt&) {
                    compile_break_stmt(stmt.line, stmt.column);
                },
                [&](const ContinueStmt&) {
                    compile_continue_stmt(stmt.line, stmt.column);
                },
                [&](const ReturnStmt& ret) {
                    compile_return_stmt(ret, stmt.line, stmt.column);
                },
                [&](const ExprStmt& expr_stmt) {
                    if (expr_stmt.expression != nullptr) {
                        (void)compile_expr(*expr_stmt.expression);
                        emit(OpCode::Pop, 0, stmt.line, stmt.column);
                    }
                },
                [&](const VarDecl& var) { compile_local_var(var); },
            },
            stmt.node);
    }

    void compile_block_stmt(const BlockStmt& block) {
        enter_scope();
        for (const auto& child : block.statements) {
            if (child != nullptr) {
                compile_stmt(*child);
            }
        }
        exit_scope();
    }

    void compile_local_var(const VarDecl& var) {
        const auto var_type =
            parse_type_name(var.type_name).value_or(TypeKind::Error);
        if (var_type == TypeKind::Error || var_type == TypeKind::Void) {
            report_error(var.line, var.column,
                         "invalid variable type '" + var.type_name + "'");
            return;
        }

        if (var.initializer != nullptr) {
            const TypeKind init_type = compile_expr(*var.initializer);
            emit_coercion(var_type, init_type, var.initializer->line,
                          var.initializer->column);
        } else {
            emit_default_value(var_type, var.line, var.column);
        }

        const std::uint32_t slot = allocate_local_slot(var.line, var.column);
        const auto [it, inserted] = scopes_.back().bindings.try_emplace(
            var.name, LocalBinding{.slot = slot, .type = var_type});
        (void)it;
        if (!inserted) {
            report_error(var.line, var.column,
                         "redefinition of '" + var.name + "'");
        }
        emit(OpCode::StoreLocal, slot, var.line, var.column);
    }

    void compile_if_stmt(const IfStmt& if_stmt) {
        if (if_stmt.condition == nullptr) {
            return;
        }
        (void)compile_expr(*if_stmt.condition);
        const std::size_t else_jump = emit_jump(
            OpCode::JumpIfFalse, if_stmt.condition->line,
            if_stmt.condition->column);

        if (if_stmt.then_branch != nullptr) {
            compile_stmt(*if_stmt.then_branch);
        }

        if (if_stmt.else_branch == nullptr) {
            patch_jump(else_jump, if_stmt.condition->line,
                       if_stmt.condition->column);
            return;
        }

        const std::size_t end_jump = emit_jump(
            OpCode::Jump, if_stmt.else_branch->line,
            if_stmt.else_branch->column);
        patch_jump(else_jump, if_stmt.else_branch->line,
                   if_stmt.else_branch->column);
        compile_stmt(*if_stmt.else_branch);
        patch_jump(end_jump, if_stmt.else_branch->line,
                   if_stmt.else_branch->column);
    }

    void patch_jump_to(std::size_t jump_index, std::size_t target_ip, int line,
                       int column) {
        if (current_chunk_ == nullptr ||
            jump_index >= current_chunk_->code.size()) {
            return;
        }
        if (target_ip > std::numeric_limits<std::uint32_t>::max()) {
            report_error(line, column, "bytecode jump target out of range");
            return;
        }
        current_chunk_->code[jump_index].operand =
            static_cast<std::uint32_t>(target_ip);
    }

    void patch_jump_list(const std::vector<std::size_t>& jumps,
                         std::size_t target_ip, int line, int column) {
        if (target_ip > std::numeric_limits<std::uint32_t>::max()) {
            report_error(line, column, "bytecode jump target out of range");
            return;
        }
        const auto target = static_cast<std::uint32_t>(target_ip);
        for (const std::size_t jump_idx : jumps) {
            if (current_chunk_ != nullptr &&
                jump_idx < current_chunk_->code.size()) {
                current_chunk_->code[jump_idx].operand = target;
            }
        }
    }

    void compile_while_stmt(const WhileStmt& while_stmt) {
        if (while_stmt.condition == nullptr || current_chunk_ == nullptr) {
            return;
        }
        const std::size_t cond_ip = current_chunk_->code.size();
        (void)compile_expr(*while_stmt.condition);
        const std::size_t exit_jump = emit_jump(
            OpCode::JumpIfFalse, while_stmt.condition->line,
            while_stmt.condition->column);

        loop_stack_.emplace_back();
        if (while_stmt.body != nullptr) {
            compile_stmt(*while_stmt.body);
        }

        const std::size_t back_jump = emit_jump(
            OpCode::Jump, while_stmt.condition->line,
            while_stmt.condition->column);
        patch_jump_to(back_jump, cond_ip, while_stmt.condition->line,
                      while_stmt.condition->column);

        const std::size_t end_ip = current_chunk_->code.size();
        patch_jump(exit_jump, while_stmt.condition->line,
                   while_stmt.condition->column);
        patch_jump_list(loop_stack_.back().continue_jumps, cond_ip,
                        while_stmt.condition->line,
                        while_stmt.condition->column);
        patch_jump_list(loop_stack_.back().break_jumps, end_ip,
                        while_stmt.condition->line,
                        while_stmt.condition->column);
        loop_stack_.pop_back();
    }

    void compile_for_stmt(const ForStmt& for_stmt, int stmt_line,
                          int stmt_column) {
        if (current_chunk_ == nullptr) {
            return;
        }
        enter_scope();
        for (const auto& init_stmt : for_stmt.init) {
            if (init_stmt != nullptr) {
                compile_stmt(*init_stmt);
            }
        }

        const std::size_t cond_ip = current_chunk_->code.size();
        std::optional<std::size_t> exit_jump;
        const int ref_line = for_stmt.condition != nullptr
                                 ? for_stmt.condition->line
                                 : (for_stmt.step != nullptr
                                        ? for_stmt.step->line
                                        : stmt_line);
        const int ref_col = for_stmt.condition != nullptr
                                ? for_stmt.condition->column
                                : (for_stmt.step != nullptr
                                       ? for_stmt.step->column
                                       : stmt_column);
        if (for_stmt.condition != nullptr) {
            (void)compile_expr(*for_stmt.condition);
            exit_jump = emit_jump(OpCode::JumpIfFalse, ref_line, ref_col);
        }

        loop_stack_.emplace_back();
        if (for_stmt.body != nullptr) {
            compile_stmt(*for_stmt.body);
        }

        const std::size_t step_ip = current_chunk_->code.size();
        patch_jump_list(loop_stack_.back().continue_jumps, step_ip, ref_line,
                        ref_col);
        if (for_stmt.step != nullptr) {
            (void)compile_expr(*for_stmt.step);
            emit(OpCode::Pop, 0, for_stmt.step->line, for_stmt.step->column);
        }

        const std::size_t back_jump = emit_jump(OpCode::Jump, ref_line, ref_col);
        patch_jump_to(back_jump, cond_ip, ref_line, ref_col);

        const std::size_t end_ip = current_chunk_->code.size();
        if (exit_jump.has_value()) {
            patch_jump(*exit_jump, ref_line, ref_col);
        }
        patch_jump_list(loop_stack_.back().break_jumps, end_ip, ref_line,
                        ref_col);
        loop_stack_.pop_back();
        exit_scope();
    }

    void compile_break_stmt(int line, int column) {
        if (loop_stack_.empty()) {
            report_error(line, column, "break statement not within a loop");
            return;
        }
        loop_stack_.back().break_jumps.push_back(
            emit_jump(OpCode::Jump, line, column));
    }

    void compile_continue_stmt(int line, int column) {
        if (loop_stack_.empty()) {
            report_error(line, column, "continue statement not within a loop");
            return;
        }
        loop_stack_.back().continue_jumps.push_back(
            emit_jump(OpCode::Jump, line, column));
    }

    void compile_return_stmt(const ReturnStmt& ret, int line, int column) {
        if (ret.value == nullptr) {
            emit(OpCode::ReturnVoid, 0, line, column);
            return;
        }
        const TypeKind value_type = compile_expr(*ret.value);
        if (current_return_type_ != TypeKind::Void) {
            emit_coercion(current_return_type_, value_type, line, column);
        }
        emit(OpCode::Return, 0, line, column);
    }

    [[nodiscard]] TypeKind compile_expr(const Expr& expr) {
        return std::visit(
            detail::Overloaded{
                [&](const LiteralExpr& lit) {
                    return compile_literal_expr(lit, expr.line, expr.column);
                },
                [&](const VarExpr& var) {
                    return compile_var_expr(var, expr.line, expr.column);
                },
                [&](const UnaryExpr& unary) {
                    return compile_unary_expr(unary, expr.line, expr.column);
                },
                [&](const BinaryExpr& binary) {
                    return compile_binary_expr(binary, expr.line, expr.column);
                },
                [&](const AssignExpr& assign) {
                    return compile_assign_expr(assign, expr.line, expr.column);
                },
                [&](const CallExpr& call) {
                    return compile_call_expr(call, expr.line, expr.column);
                },
            },
            expr.node);
    }

    [[nodiscard]] TypeKind compile_literal_expr(const LiteralExpr& lit,
                                                int line, int column) {
        const Value val = std::visit(
            [](const auto& raw) { return Value{.data = raw}; }, lit.value);
        emit_const_value(val, line, column);
        return val.type();
    }

    [[nodiscard]] TypeKind compile_var_expr(const VarExpr& var, int line,
                                            int column) {
        const auto slot = resolve_variable(var.name);
        if (!slot.has_value()) {
            report_error(line, column,
                         "use of undeclared identifier '" + var.name + "'");
            return TypeKind::Error;
        }
        emit_load(*slot, line, column);
        return slot->type;
    }

    [[nodiscard]] TypeKind compile_update_expr(const UnaryExpr& unary, int line,
                                               int column) {
        const auto* target_var = std::get_if<VarExpr>(&unary.operand->node);
        if (target_var == nullptr) {
            report_error(unary.operand->line, unary.operand->column,
                         "expression is not assignable");
            return TypeKind::Error;
        }
        const auto slot = resolve_variable(target_var->name);
        if (!slot.has_value()) {
            report_error(unary.operand->line, unary.operand->column,
                         "use of undeclared identifier '" + target_var->name +
                             "'");
            return TypeKind::Error;
        }
        if (slot->type != TypeKind::Int && slot->type != TypeKind::Float) {
            report_error(line, column,
                         "invalid operand type '" +
                             std::string(type_name(slot->type)) +
                             "' for unary '" +
                             std::string(unary_op_symbol(unary.op)) + "'");
            return TypeKind::Error;
        }

        const bool is_inc = unary.op == UnaryOp::PreIncrement ||
                            unary.op == UnaryOp::PostIncrement;
        const bool is_prefix = unary.op == UnaryOp::PreIncrement ||
                               unary.op == UnaryOp::PreDecrement;
        const Value delta = slot->type == TypeKind::Float
                                ? Value{.data = 1.0}
                                : Value{.data = std::int64_t{1}};

        emit_load(*slot, line, column);
        if (!is_prefix) {
            emit(OpCode::Dup, 0, line, column);
        }
        emit_const_value(delta, line, column);
        emit(is_inc ? OpCode::Add : OpCode::Sub, 0, line, column);
        if (is_prefix) {
            emit(OpCode::Dup, 0, line, column);
        }
        emit_store(*slot, line, column);
        return slot->type;
    }

    [[nodiscard]] TypeKind compile_unary_expr(const UnaryExpr& unary, int line,
                                              int column) {
        if (unary.operand == nullptr) {
            report_error(line, column, "missing unary operand");
            return TypeKind::Error;
        }
        if (unary.op == UnaryOp::PreIncrement ||
            unary.op == UnaryOp::PreDecrement ||
            unary.op == UnaryOp::PostIncrement ||
            unary.op == UnaryOp::PostDecrement) {
            return compile_update_expr(unary, line, column);
        }

        const TypeKind operand_type = compile_expr(*unary.operand);
        if (unary.op == UnaryOp::LogicalNot) {
            emit(OpCode::Not, 0, line, column);
            return TypeKind::Bool;
        }
        emit(OpCode::Neg, 0, line, column);
        return operand_type == TypeKind::Float ? TypeKind::Float
                                               : TypeKind::Int;
    }

    [[nodiscard]] TypeKind compile_logical_binary(const BinaryExpr& binary,
                                                  int line, int column) {
        const bool is_and = binary.op == BinaryOp::LogicalAnd;
        (void)compile_expr(*binary.lhs);
        const std::size_t short_jump = emit_jump(
            is_and ? OpCode::JumpIfFalse : OpCode::JumpIfTrue, line, column);

        const TypeKind rhs_type = compile_expr(*binary.rhs);
        if (rhs_type != TypeKind::Bool) {
            emit(OpCode::ToBool, 0, binary.rhs->line, binary.rhs->column);
        }
        const std::size_t end_jump = emit_jump(OpCode::Jump, line, column);

        patch_jump(short_jump, line, column);
        emit(is_and ? OpCode::PushFalse : OpCode::PushTrue, 0, line, column);
        patch_jump(end_jump, line, column);
        return TypeKind::Bool;
    }

    [[nodiscard]] TypeKind compile_binary_expr(const BinaryExpr& binary,
                                               int line, int column) {
        if (binary.lhs == nullptr || binary.rhs == nullptr) {
            report_error(line, column, "missing binary operand");
            return TypeKind::Error;
        }
        if (binary.op == BinaryOp::LogicalAnd ||
            binary.op == BinaryOp::LogicalOr) {
            return compile_logical_binary(binary, line, column);
        }

        const TypeKind lhs_type = compile_expr(*binary.lhs);
        const TypeKind rhs_type = compile_expr(*binary.rhs);
        const auto opcode = binary_op_to_opcode(binary.op);
        if (!opcode.has_value()) {
            report_error(line, column, "unsupported binary operator");
            return TypeKind::Error;
        }
        emit(*opcode, 0, line, column);
        return infer_binary_type(binary.op, lhs_type, rhs_type);
    }

    [[nodiscard]] TypeKind compile_assign_expr(const AssignExpr& assign,
                                               int line, int column) {
        if (assign.target == nullptr || assign.value == nullptr) {
            report_error(line, column, "invalid assignment");
            return TypeKind::Error;
        }
        const auto* target_var = std::get_if<VarExpr>(&assign.target->node);
        if (target_var == nullptr) {
            report_error(assign.target->line, assign.target->column,
                         "expression is not assignable");
            return TypeKind::Error;
        }

        // Evaluate RHS before reading LHS slot to match Interpreter order.
        const TypeKind rhs_type = compile_expr(*assign.value);
        const auto slot = resolve_variable(target_var->name);
        if (!slot.has_value()) {
            report_error(assign.target->line, assign.target->column,
                         "use of undeclared identifier '" + target_var->name +
                             "'");
            return TypeKind::Error;
        }

        TypeKind computed_type = rhs_type;
        if (assign.op != AssignOp::Assign) {
            const BinaryOp bin_op = compound_assign_binary_op(assign.op);
            const auto opcode = binary_op_to_opcode(bin_op);
            if (!opcode.has_value()) {
                report_error(line, column, "unsupported assignment operator");
                return TypeKind::Error;
            }
            emit_load(*slot, line, column);
            emit(OpCode::Swap, 0, line, column);
            emit(*opcode, 0, line, column);
            computed_type = infer_binary_type(bin_op, slot->type, rhs_type);
        }

        emit_coercion(slot->type, computed_type, line, column);
        emit(OpCode::Dup, 0, line, column);
        emit_store(*slot, line, column);
        return slot->type;
    }

    [[nodiscard]] TypeKind compile_call_expr(const CallExpr& call, int line,
                                             int column) {
        if (call.callee == "print") {
            for (const auto& arg : call.arguments) {
                if (arg != nullptr) {
                    (void)compile_expr(*arg);
                }
            }
            if (call.arguments.size() >
                std::numeric_limits<std::uint32_t>::max()) {
                report_error(line, column, "too many arguments for 'print'");
                return TypeKind::Error;
            }
            emit(OpCode::Print,
                 static_cast<std::uint32_t>(call.arguments.size()), line,
                 column);
            return TypeKind::Int;
        }

        const auto fn_it = functions_.find(call.callee);
        if (fn_it == functions_.end()) {
            report_error(line, column,
                         "call to undeclared function '" + call.callee + "'");
            return TypeKind::Error;
        }
        const FunctionEntry& entry = fn_it->second;
        if (call.arguments.size() != entry.param_types.size()) {
            report_error(line, column,
                         "function '" + call.callee + "' expects " +
                             std::to_string(entry.param_types.size()) +
                             " argument(s), but got " +
                             std::to_string(call.arguments.size()));
            return TypeKind::Error;
        }
        for (std::size_t idx = 0; idx < call.arguments.size(); ++idx) {
            if (call.arguments[idx] == nullptr) {
                report_error(line, column, "invalid call argument");
                return TypeKind::Error;
            }
            const TypeKind arg_type = compile_expr(*call.arguments[idx]);
            if (idx < entry.param_types.size()) {
                emit_coercion(entry.param_types[idx], arg_type, line, column);
            }
        }
        emit(OpCode::Call, entry.id, line, column);
        return entry.return_type;
    }

    const Program& program_;
    BytecodeModule module_;
    std::vector<Diagnostic> diagnostics_;
    std::unordered_map<std::string_view, FunctionEntry> functions_;
    std::unordered_map<std::string_view, LocalBinding> globals_;
    FunctionChunk* current_chunk_{nullptr};
    TypeKind current_return_type_{TypeKind::Void};
    std::vector<LocalScope> scopes_;
    std::vector<LoopContext> loop_stack_;
    std::uint32_t next_slot_{0};
    std::uint32_t max_locals_{0};
};

}  // namespace

BytecodeCompiler::BytecodeCompiler(const Program& program) noexcept
    : program_(&program) {}

CompileResult BytecodeCompiler::compile() const {
    CompilerImpl impl(*program_);
    return impl.compile();
}

}  // namespace minicc
