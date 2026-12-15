#ifndef MINICC_INTERPRETER_H
#define MINICC_INTERPRETER_H

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "minicc/ast.h"
#include "minicc/diagnostic.h"
#include "minicc/sema.h"

namespace minicc {

struct Value {
    std::variant<std::monostate, std::int64_t, double, bool, std::string> data{
        std::int64_t{0}};

    [[nodiscard]] bool is_void() const noexcept;
    [[nodiscard]] bool is_int() const noexcept;
    [[nodiscard]] bool is_float() const noexcept;
    [[nodiscard]] bool is_bool() const noexcept;
    [[nodiscard]] bool is_string() const noexcept;
    [[nodiscard]] TypeKind type() const noexcept;
    [[nodiscard]] std::int64_t as_int() const noexcept;
    [[nodiscard]] double as_double() const noexcept;
    [[nodiscard]] bool as_bool() const noexcept;
    [[nodiscard]] std::string_view as_string() const noexcept;
    [[nodiscard]] bool is_truthy() const noexcept;

    [[nodiscard]] bool operator==(const Value& other) const = default;
};

[[nodiscard]] std::string format_value(const Value& value);

struct InterpreterOptions {
    std::ostream* output{nullptr};
    std::size_t max_call_depth{1024};
    std::size_t max_steps{1'000'000};
};

struct RunResult {
    std::optional<Value> return_value;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept { return diagnostics.empty(); }
};

class Interpreter {
public:
    explicit Interpreter(const Program& program,
                         InterpreterOptions options = {}) noexcept;

    [[nodiscard]] RunResult run() const;

private:
    const Program* program_{nullptr};
    InterpreterOptions options_;
};

}  // namespace minicc

#endif  // MINICC_INTERPRETER_H
