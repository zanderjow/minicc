#ifndef MINICC_VM_H
#define MINICC_VM_H

#include "minicc/bytecode.h"
#include "minicc/interpreter.h"

namespace minicc {

class VirtualMachine {
public:
    explicit VirtualMachine(const BytecodeModule& module,
                            InterpreterOptions options = {}) noexcept;

    [[nodiscard]] RunResult run() const;

private:
    const BytecodeModule* module_{nullptr};
    InterpreterOptions options_;
};

}  // namespace minicc

#endif  // MINICC_VM_H
