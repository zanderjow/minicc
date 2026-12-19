#ifndef MINICC_COMPILER_H
#define MINICC_COMPILER_H

#include <optional>
#include <vector>

#include "minicc/ast.h"
#include "minicc/bytecode.h"
#include "minicc/diagnostic.h"

namespace minicc {

struct CompileResult {
    std::optional<BytecodeModule> module;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept {
        return diagnostics.empty() && module.has_value();
    }
};

class BytecodeCompiler {
public:
    explicit BytecodeCompiler(const Program& program) noexcept;

    [[nodiscard]] CompileResult compile() const;

private:
    const Program* program_{nullptr};
};

}  // namespace minicc

#endif  // MINICC_COMPILER_H
