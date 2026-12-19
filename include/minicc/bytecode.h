#ifndef MINICC_BYTECODE_H
#define MINICC_BYTECODE_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "minicc/interpreter.h"
#include "minicc/sema.h"

namespace minicc {

enum class OpCode : std::uint8_t {
    PushConst,
    PushTrue,
    PushFalse,
    Pop,
    Dup,
    Swap,
    LoadLocal,
    StoreLocal,
    LoadGlobal,
    StoreGlobal,
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Neg,
    Not,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    ToInt,
    ToFloat,
    ToBool,
    Jump,
    JumpIfFalse,
    JumpIfTrue,
    Call,
    Print,
    Return,
    ReturnVoid,
    MissingReturn,
};

struct SourceLocation {
    int line{0};
    int column{0};
};

struct Instruction {
    OpCode opcode{OpCode::ReturnVoid};
    std::uint32_t operand{0};
};

struct GlobalInfo {
    std::string name;
    TypeKind type{TypeKind::Int};
};

struct FunctionChunk {
    std::string name;
    TypeKind return_type{TypeKind::Void};
    std::vector<TypeKind> param_types;
    std::vector<std::string> param_names;
    std::uint32_t arity{0};
    std::uint32_t max_locals{0};
    int line{0};
    int column{0};
    std::vector<Instruction> code;
    std::vector<SourceLocation> locations;

    std::size_t emit(OpCode opcode, std::uint32_t operand, int instr_line,
                     int instr_column);
};

struct BytecodeModule {
    std::vector<Value> constants;
    std::vector<GlobalInfo> globals;
    std::optional<FunctionChunk> init_function;
    std::vector<FunctionChunk> functions;
    std::optional<std::uint32_t> main_function_id;
};

[[nodiscard]] std::string_view opcode_name(OpCode opcode) noexcept;
[[nodiscard]] std::string disassemble_function(const FunctionChunk& fn,
                                               const BytecodeModule& module);
[[nodiscard]] std::string disassemble(const BytecodeModule& module);

}  // namespace minicc

#endif  // MINICC_BYTECODE_H
