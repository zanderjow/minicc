#include "minicc/vm.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "minicc/ast.h"
#include "minicc/bytecode.h"
#include "minicc/detail/runtime_ops.h"
#include "minicc/diagnostic.h"
#include "minicc/interpreter.h"
#include "minicc/sema.h"

namespace minicc {

namespace {

struct CallFrame {
    const FunctionChunk* chunk{nullptr};
    std::size_t ip{0};
    std::size_t slot_base{0};
};

[[nodiscard]] RunResult make_failed_result(Diagnostic diag) {
    RunResult result;
    result.diagnostics.push_back(std::move(diag));
    return result;
}

[[nodiscard]] std::optional<BinaryOp> opcode_to_binary_op(
    OpCode opcode) noexcept {
    switch (opcode) {
        case OpCode::Add:
            return BinaryOp::Add;
        case OpCode::Sub:
            return BinaryOp::Sub;
        case OpCode::Mul:
            return BinaryOp::Mul;
        case OpCode::Div:
            return BinaryOp::Div;
        case OpCode::Mod:
            return BinaryOp::Mod;
        case OpCode::Equal:
            return BinaryOp::Equal;
        case OpCode::NotEqual:
            return BinaryOp::NotEqual;
        case OpCode::Less:
            return BinaryOp::Less;
        case OpCode::LessEqual:
            return BinaryOp::LessEqual;
        case OpCode::Greater:
            return BinaryOp::Greater;
        case OpCode::GreaterEqual:
            return BinaryOp::GreaterEqual;
        default:
            return std::nullopt;
    }
}

class VmImpl {
public:
    VmImpl(const BytecodeModule& module, InterpreterOptions options)
        : module_(module), options_(options) {
        globals_.reserve(module_.globals.size());
        for (const auto& global : module_.globals) {
            globals_.push_back(detail::default_value_for(global.type));
        }
        stack_.reserve(256);
    }

    [[nodiscard]] RunResult run() {
        if (module_.init_function.has_value()) {
            const auto init_err = execute_chunk(*module_.init_function, true);
            if (init_err.has_value()) {
                return make_failed_result(*init_err);
            }
        }

        if (!module_.main_function_id.has_value() ||
            *module_.main_function_id >= module_.functions.size()) {
            return make_failed_result(detail::make_runtime_error(
                0, 0, "entry function 'main' not found"));
        }

        const FunctionChunk& main_fn =
            module_.functions[*module_.main_function_id];
        if (main_fn.arity != 0) {
            return make_failed_result(detail::make_runtime_error(
                main_fn.line, main_fn.column,
                "entry function 'main' must take no parameters"));
        }

        std::optional<Value> final_result;
        const auto err =
            execute_chunk(main_fn, false, &final_result);
        if (err.has_value()) {
            return make_failed_result(*err);
        }

        RunResult out;
        out.return_value = std::move(final_result);
        return out;
    }

private:
    [[nodiscard]] std::optional<Diagnostic> consume_step(
        const SourceLocation& loc) {
        if (options_.max_steps == 0) {
            return std::nullopt;
        }
        ++steps_;
        if (steps_ > options_.max_steps) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "execution step limit exceeded");
        }
        return std::nullopt;
    }

    [[nodiscard]] std::size_t operand_count() const noexcept {
        if (frames_.empty()) {
            return stack_.size();
        }
        const CallFrame& frame = frames_.back();
        const std::size_t base = frame.slot_base + frame.chunk->max_locals;
        return stack_.size() >= base ? stack_.size() - base : 0;
    }

    [[nodiscard]] std::optional<Diagnostic> push_frame(
        const FunctionChunk& fn, const SourceLocation& call_loc,
        bool count_depth) {
        const std::size_t active_depth =
            frames_.size() >= call_depth_offset_
                ? frames_.size() - call_depth_offset_
                : 0;
        if (count_depth && active_depth >= options_.max_call_depth) {
            return detail::make_runtime_error(
                call_loc.line, call_loc.column,
                "maximum call stack depth exceeded");
        }
        if (operand_count() < fn.arity) {
            return detail::make_runtime_error(
                call_loc.line, call_loc.column,
                "stack underflow calling '" + fn.name + "'");
        }
        const std::size_t slot_base = stack_.size() - fn.arity;
        if (fn.max_locals < fn.arity) {
            return detail::make_runtime_error(
                call_loc.line, call_loc.column,
                "invalid local slot count in '" + fn.name + "'");
        }
        const std::size_t required = slot_base + fn.max_locals;
        if (stack_.size() < required) {
            stack_.resize(required, Value{.data = std::int64_t{0}});
        }
        frames_.push_back(
            CallFrame{.chunk = &fn, .ip = 0, .slot_base = slot_base});
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> execute_chunk(
        const FunctionChunk& entry, bool is_init,
        std::optional<Value>* final_result = nullptr) {
        stack_.clear();
        frames_.clear();
        call_depth_offset_ = is_init ? 1 : 0;
        if (auto err = push_frame(
                entry,
                SourceLocation{.line = entry.line, .column = entry.column},
                !is_init);
            err.has_value()) {
            return err;
        }

        std::optional<Value> return_value;
        while (!frames_.empty()) {
            const CallFrame& active = frames_.back();
            const FunctionChunk& chunk = *active.chunk;
            if (active.ip >= chunk.code.size()) {
                return detail::make_runtime_error(
                    chunk.line, chunk.column,
                    "instruction pointer out of bounds in '" + chunk.name +
                        "'");
            }

            const std::size_t ip = active.ip;
            const Instruction instr = chunk.code[ip];
            const SourceLocation loc = ip < chunk.locations.size()
                                           ? chunk.locations[ip]
                                           : SourceLocation{};
            frames_.back().ip = ip + 1;

            if (auto limit_err = consume_step(loc); limit_err.has_value()) {
                return limit_err;
            }

            if (auto err = dispatch(instr, loc, return_value);
                err.has_value()) {
                return err;
            }
        }

        if (final_result != nullptr) {
            *final_result = std::move(return_value);
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> dispatch(
        const Instruction& instr, const SourceLocation& loc,
        std::optional<Value>& final_result) {
        if (const auto bin_op = opcode_to_binary_op(instr.opcode);
            bin_op.has_value()) {
            return exec_binary_op(*bin_op, loc);
        }

        switch (instr.opcode) {
            case OpCode::PushConst:
            case OpCode::PushTrue:
            case OpCode::PushFalse:
            case OpCode::Pop:
            case OpCode::Dup:
            case OpCode::Swap:
            case OpCode::LoadLocal:
            case OpCode::StoreLocal:
            case OpCode::LoadGlobal:
            case OpCode::StoreGlobal:
                return exec_stack_and_slot_op(instr, loc);
            case OpCode::Neg:
            case OpCode::Not:
                return exec_unary_op(instr.opcode, loc);
            case OpCode::ToInt:
                return exec_cast_op(TypeKind::Int, loc);
            case OpCode::ToFloat:
                return exec_cast_op(TypeKind::Float, loc);
            case OpCode::ToBool:
                return exec_cast_op(TypeKind::Bool, loc);
            case OpCode::Jump:
            case OpCode::JumpIfFalse:
            case OpCode::JumpIfTrue:
                return exec_jump(instr, loc);
            case OpCode::Call:
                return exec_call(instr.operand, loc);
            case OpCode::Print:
                return exec_print(instr.operand, loc);
            case OpCode::Return:
                return exec_return(false, loc, final_result);
            case OpCode::ReturnVoid:
                return exec_return(true, loc, final_result);
            case OpCode::MissingReturn:
                return detail::make_runtime_error(
                    loc.line, loc.column,
                    "control reaches end of function '" +
                        frames_.back().chunk->name + "' without return");
            default:
                return detail::make_runtime_error(loc.line, loc.column,
                                                  "unknown bytecode opcode");
        }
    }

    [[nodiscard]] std::optional<Diagnostic> exec_stack_and_slot_op(
        const Instruction& instr, const SourceLocation& loc) {
        switch (instr.opcode) {
            case OpCode::PushConst:
                if (instr.operand >= module_.constants.size()) {
                    return detail::make_runtime_error(
                        loc.line, loc.column, "constant index out of bounds");
                }
                stack_.push_back(module_.constants[instr.operand]);
                return std::nullopt;
            case OpCode::PushTrue:
                stack_.push_back(Value{.data = true});
                return std::nullopt;
            case OpCode::PushFalse:
                stack_.push_back(Value{.data = false});
                return std::nullopt;
            case OpCode::Pop:
                if (operand_count() < 1) {
                    return detail::make_runtime_error(loc.line, loc.column,
                                                      "stack underflow");
                }
                stack_.pop_back();
                return std::nullopt;
            case OpCode::Dup:
                if (operand_count() < 1) {
                    return detail::make_runtime_error(loc.line, loc.column,
                                                      "stack underflow");
                }
                stack_.push_back(stack_.back());
                return std::nullopt;
            case OpCode::Swap:
                if (operand_count() < 2) {
                    return detail::make_runtime_error(loc.line, loc.column,
                                                      "stack underflow");
                }
                std::swap(stack_[stack_.size() - 1], stack_[stack_.size() - 2]);
                return std::nullopt;
            case OpCode::LoadLocal:
                return exec_load_local(instr.operand, loc);
            case OpCode::StoreLocal:
                return exec_store_local(instr.operand, loc);
            case OpCode::LoadGlobal:
                return exec_load_global(instr.operand, loc);
            case OpCode::StoreGlobal:
                return exec_store_global(instr.operand, loc);
            default:
                return detail::make_runtime_error(loc.line, loc.column,
                                                  "invalid stack opcode");
        }
    }

    [[nodiscard]] std::optional<Diagnostic> exec_load_local(
        std::uint32_t slot, const SourceLocation& loc) {
        const CallFrame& frame = frames_.back();
        if (slot >= frame.chunk->max_locals ||
            frame.slot_base + slot >= stack_.size()) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "local slot out of bounds");
        }
        stack_.push_back(stack_[frame.slot_base + slot]);
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> exec_store_local(
        std::uint32_t slot, const SourceLocation& loc) {
        const CallFrame& frame = frames_.back();
        if (operand_count() < 1) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "stack underflow");
        }
        if (slot >= frame.chunk->max_locals ||
            frame.slot_base + slot >= stack_.size()) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "local slot out of bounds");
        }
        stack_[frame.slot_base + slot] = std::move(stack_.back());
        stack_.pop_back();
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> exec_load_global(
        std::uint32_t slot, const SourceLocation& loc) {
        if (slot >= globals_.size()) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "global slot out of bounds");
        }
        stack_.push_back(globals_[slot]);
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> exec_store_global(
        std::uint32_t slot, const SourceLocation& loc) {
        if (operand_count() < 1) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "stack underflow");
        }
        if (slot >= globals_.size()) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "global slot out of bounds");
        }
        globals_[slot] = std::move(stack_.back());
        stack_.pop_back();
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> exec_binary_op(
        BinaryOp op, const SourceLocation& loc) {
        if (operand_count() < 2) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "stack underflow");
        }
        const Value rhs = std::move(stack_.back());
        stack_.pop_back();
        const Value lhs = std::move(stack_.back());
        stack_.pop_back();

        const detail::EvalResult res =
            detail::eval_binary_values(op, lhs, rhs, loc.line, loc.column);
        if (!res.ok()) {
            return res.error;
        }
        stack_.push_back(*res.value);
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> exec_unary_op(
        OpCode opcode, const SourceLocation& loc) {
        if (operand_count() < 1) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "stack underflow");
        }
        const Value val = std::move(stack_.back());
        stack_.pop_back();

        if (opcode == OpCode::Not) {
            if (!detail::is_scalar_value(val)) {
                return detail::make_runtime_error(
                    loc.line, loc.column,
                    "invalid operand type for unary operator");
            }
            stack_.push_back(Value{.data = !val.is_truthy()});
            return std::nullopt;
        }

        const detail::EvalResult res =
            detail::eval_negate_value(val, loc.line, loc.column);
        if (!res.ok()) {
            return res.error;
        }
        stack_.push_back(*res.value);
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> exec_cast_op(
        TypeKind target, const SourceLocation& loc) {
        if (operand_count() < 1) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "stack underflow");
        }
        const Value val = std::move(stack_.back());
        stack_.pop_back();

        const detail::EvalResult res =
            detail::coerce_value(target, val, loc.line, loc.column);
        if (!res.ok()) {
            return res.error;
        }
        stack_.push_back(*res.value);
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> exec_jump(
        const Instruction& instr, const SourceLocation& loc) {
        CallFrame& frame = frames_.back();
        if (instr.operand >= frame.chunk->code.size()) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "jump target out of bounds");
        }
        if (instr.opcode == OpCode::Jump) {
            frame.ip = instr.operand;
            return std::nullopt;
        }
        if (operand_count() < 1) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "stack underflow");
        }
        const Value cond = std::move(stack_.back());
        stack_.pop_back();
        const bool truth = cond.is_truthy();
        if ((instr.opcode == OpCode::JumpIfFalse && !truth) ||
            (instr.opcode == OpCode::JumpIfTrue && truth)) {
            frame.ip = instr.operand;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> exec_call(
        std::uint32_t func_id, const SourceLocation& loc) {
        if (func_id >= module_.functions.size()) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "function id out of bounds");
        }
        const FunctionChunk& callee = module_.functions[func_id];
        return push_frame(callee, loc, true);
    }

    [[nodiscard]] std::optional<Diagnostic> exec_print(
        std::uint32_t arg_count, const SourceLocation& loc) {
        if (arg_count == 0) {
            return detail::make_runtime_error(
                loc.line, loc.column,
                "function 'print' expects at least 1 argument(s), but got 0");
        }
        if (operand_count() < arg_count) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "stack underflow in 'print'");
        }
        const std::size_t base = stack_.size() - arg_count;
        for (std::size_t idx = base; idx < stack_.size(); ++idx) {
            if (stack_[idx].is_void()) {
                return detail::make_runtime_error(
                    loc.line, loc.column,
                    "builtin 'print' cannot print value of type 'void'");
            }
        }
        if (options_.output != nullptr) {
            std::ostream& out = *options_.output;
            for (std::size_t idx = 0; idx < arg_count; ++idx) {
                if (idx > 0) {
                    out.put(' ');
                }
                out << format_value(stack_[base + idx]);
            }
            out.put('\n');
        }
        stack_.resize(base);
        stack_.push_back(Value{.data = std::int64_t{0}});
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Diagnostic> exec_return(
        bool is_void, const SourceLocation& loc,
        std::optional<Value>& final_result) {
        const CallFrame& frame = frames_.back();
        const TypeKind ret_type = frame.chunk->return_type;
        const std::size_t slot_base = frame.slot_base;

        Value ret_val{.data = std::monostate{}};
        if (!is_void) {
            if (operand_count() < 1) {
                return detail::make_runtime_error(loc.line, loc.column,
                                                  "stack underflow");
            }
            ret_val = std::move(stack_.back());
            stack_.pop_back();
            if (ret_type != TypeKind::Void && ret_val.is_void()) {
                return detail::make_runtime_error(loc.line, loc.column,
                                                  "missing return value");
            }
        } else if (ret_type != TypeKind::Void) {
            return detail::make_runtime_error(loc.line, loc.column,
                                              "missing return value");
        }

        const detail::EvalResult coerced =
            detail::coerce_value(ret_type, ret_val, loc.line, loc.column);
        if (!coerced.ok()) {
            return coerced.error;
        }

        frames_.pop_back();
        stack_.resize(slot_base);
        if (frames_.empty()) {
            final_result = *coerced.value;
        } else {
            stack_.push_back(*coerced.value);
        }
        return std::nullopt;
    }

    const BytecodeModule& module_;
    InterpreterOptions options_;
    std::vector<Value> globals_;
    std::vector<Value> stack_;
    std::vector<CallFrame> frames_;
    std::size_t call_depth_offset_{0};
    std::size_t steps_{0};
};

}  // namespace

VirtualMachine::VirtualMachine(const BytecodeModule& module,
                               InterpreterOptions options) noexcept
    : module_(&module), options_(options) {}

RunResult VirtualMachine::run() const {
    VmImpl impl(*module_, options_);
    return impl.run();
}

}  // namespace minicc
