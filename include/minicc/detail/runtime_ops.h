#ifndef MINICC_DETAIL_RUNTIME_OPS_H
#define MINICC_DETAIL_RUNTIME_OPS_H

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "minicc/ast.h"
#include "minicc/diagnostic.h"
#include "minicc/interpreter.h"
#include "minicc/sema.h"

namespace minicc::detail {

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

[[nodiscard]] inline Diagnostic make_runtime_error(int line, int column,
                                                   std::string message) {
    return Diagnostic{
        .kind = DiagnosticKind::Runtime,
        .line = line,
        .column = column,
        .message = std::move(message),
    };
}

[[nodiscard]] inline bool is_scalar_value(const Value& value) noexcept {
    return value.is_int() || value.is_float() || value.is_bool();
}

[[nodiscard]] inline bool is_integral_value(const Value& value) noexcept {
    return value.is_int() || value.is_bool();
}

[[nodiscard]] inline Value default_value_for(TypeKind type) noexcept {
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

[[nodiscard]] inline bool add_overflows(std::int64_t lhs,
                                        std::int64_t rhs) noexcept {
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    return (rhs > 0 && lhs > kMax - rhs) || (rhs < 0 && lhs < kMin - rhs);
}

[[nodiscard]] inline bool sub_overflows(std::int64_t lhs,
                                        std::int64_t rhs) noexcept {
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    return (rhs < 0 && lhs > kMax + rhs) || (rhs > 0 && lhs < kMin + rhs);
}

[[nodiscard]] inline bool mul_overflows(std::int64_t lhs,
                                        std::int64_t rhs) noexcept {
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

[[nodiscard]] inline EvalResult coerce_value(TypeKind target,
                                             const Value& value, int line,
                                             int column) {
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

[[nodiscard]] inline EvalResult eval_int_arithmetic(BinaryOp op,
                                                    std::int64_t lhs,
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

[[nodiscard]] inline EvalResult eval_float_arithmetic(BinaryOp op, double lhs,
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
[[nodiscard]] inline EvalResult eval_relational(BinaryOp op, T lhs, T rhs,
                                                int line, int column) {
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

[[nodiscard]] inline EvalResult eval_binary_values(BinaryOp op,
                                                   const Value& lhs,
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

[[nodiscard]] inline EvalResult eval_negate_value(const Value& val, int line,
                                                  int column) {
    if (!is_scalar_value(val)) {
        return EvalResult::from_error(make_runtime_error(
            line, column, "invalid operand type for unary operator"));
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

}  // namespace minicc::detail

#endif  // MINICC_DETAIL_RUNTIME_OPS_H
