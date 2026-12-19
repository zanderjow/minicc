#include "minicc/bytecode.h"

#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>

#include "minicc/interpreter.h"
#include "minicc/sema.h"

namespace minicc {

namespace {

[[nodiscard]] bool opcode_has_operand(OpCode opcode) noexcept {
    switch (opcode) {
        case OpCode::PushConst:
        case OpCode::LoadLocal:
        case OpCode::StoreLocal:
        case OpCode::LoadGlobal:
        case OpCode::StoreGlobal:
        case OpCode::Jump:
        case OpCode::JumpIfFalse:
        case OpCode::JumpIfTrue:
        case OpCode::Call:
        case OpCode::Print:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool opcode_is_jump(OpCode opcode) noexcept {
    return opcode == OpCode::Jump || opcode == OpCode::JumpIfFalse ||
           opcode == OpCode::JumpIfTrue;
}

[[nodiscard]] std::string escape_string(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const char ch : text) {
        switch (ch) {
            case '\n':
                out += "\\n";
                break;
            case '\t':
                out += "\\t";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '"':
                out += "\\\"";
                break;
            case '\0':
                out += "\\0";
                break;
            default:
                out.push_back(ch);
                break;
        }
    }
    out.push_back('"');
    return out;
}

[[nodiscard]] std::string format_constant_value(const Value& value) {
    if (value.is_string()) {
        return escape_string(value.as_string());
    }
    return format_value(value);
}

[[nodiscard]] std::string format_ip(std::size_t ip) {
    std::ostringstream oss;
    oss << std::setw(4) << std::setfill('0') << ip;
    return oss.str();
}

[[nodiscard]] std::string format_operand_comment(const Instruction& instr,
                                                 const FunctionChunk& fn,
                                                 const BytecodeModule& module) {
    const std::size_t operand = instr.operand;
    switch (instr.opcode) {
        case OpCode::PushConst:
            if (operand < module.constants.size()) {
                return format_constant_value(module.constants[operand]);
            }
            return "<invalid const>";
        case OpCode::LoadGlobal:
        case OpCode::StoreGlobal:
            if (operand < module.globals.size()) {
                return module.globals[operand].name;
            }
            return "<invalid global>";
        case OpCode::LoadLocal:
        case OpCode::StoreLocal:
            if (operand < fn.param_names.size()) {
                return fn.param_names[operand];
            }
            return {};
        case OpCode::Jump:
        case OpCode::JumpIfFalse:
        case OpCode::JumpIfTrue:
            return "-> " + format_ip(operand);
        case OpCode::Call:
            if (operand < module.functions.size()) {
                return module.functions[operand].name;
            }
            return "<invalid function>";
        case OpCode::Print:
            return "argc=" + std::to_string(operand);
        default:
            return {};
    }
}

void format_instruction_line(std::ostringstream& out, std::size_t ip,
                             const Instruction& instr,
                             const SourceLocation& loc,
                             const FunctionChunk& fn,
                             const BytecodeModule& module) {
    const std::string loc_str =
        "[line " + std::to_string(loc.line) + ':' + std::to_string(loc.column) +
        ']';
    out << "  " << format_ip(ip) << "  " << std::left << std::setw(12)
        << loc_str << ' ';

    const std::string_view name = opcode_name(instr.opcode);
    if (!opcode_has_operand(instr.opcode)) {
        out << name << '\n';
        return;
    }

    const std::string operand_str = opcode_is_jump(instr.opcode)
                                        ? format_ip(instr.operand)
                                        : std::to_string(instr.operand);
    out << std::left << std::setw(14) << name << std::left << std::setw(8)
        << operand_str;

    const std::string comment = format_operand_comment(instr, fn, module);
    if (!comment.empty()) {
        out << " ; " << comment;
    }
    out << '\n';
}

void format_constants_section(std::ostringstream& out,
                              const BytecodeModule& module) {
    if (module.constants.empty()) {
        return;
    }
    out << ".constants\n";
    for (std::size_t idx = 0; idx < module.constants.size(); ++idx) {
        const Value& val = module.constants[idx];
        out << "  [" << idx << "] " << type_name(val.type()) << ' '
            << format_constant_value(val) << '\n';
    }
    out << '\n';
}

void format_globals_section(std::ostringstream& out,
                            const BytecodeModule& module) {
    if (module.globals.empty()) {
        return;
    }
    out << ".globals\n";
    for (std::size_t idx = 0; idx < module.globals.size(); ++idx) {
        const GlobalInfo& global = module.globals[idx];
        out << "  [" << idx << "] " << type_name(global.type) << ' '
            << global.name << '\n';
    }
    out << '\n';
}

}  // namespace

std::size_t FunctionChunk::emit(OpCode opcode, std::uint32_t operand,
                                int instr_line, int instr_column) {
    const std::size_t index = code.size();
    code.push_back(Instruction{.opcode = opcode, .operand = operand});
    locations.push_back(
        SourceLocation{.line = instr_line, .column = instr_column});
    return index;
}

std::string_view opcode_name(OpCode opcode) noexcept {
    switch (opcode) {
        case OpCode::PushConst:
            return "PUSH_CONST";
        case OpCode::PushTrue:
            return "PUSH_TRUE";
        case OpCode::PushFalse:
            return "PUSH_FALSE";
        case OpCode::Pop:
            return "POP";
        case OpCode::Dup:
            return "DUP";
        case OpCode::Swap:
            return "SWAP";
        case OpCode::LoadLocal:
            return "LOAD_LOCAL";
        case OpCode::StoreLocal:
            return "STORE_LOCAL";
        case OpCode::LoadGlobal:
            return "LOAD_GLOBAL";
        case OpCode::StoreGlobal:
            return "STORE_GLOBAL";
        case OpCode::Add:
            return "ADD";
        case OpCode::Sub:
            return "SUB";
        case OpCode::Mul:
            return "MUL";
        case OpCode::Div:
            return "DIV";
        case OpCode::Mod:
            return "MOD";
        case OpCode::Neg:
            return "NEG";
        case OpCode::Not:
            return "NOT";
        case OpCode::Equal:
            return "EQUAL";
        case OpCode::NotEqual:
            return "NOT_EQUAL";
        case OpCode::Less:
            return "LESS";
        case OpCode::LessEqual:
            return "LESS_EQUAL";
        case OpCode::Greater:
            return "GREATER";
        case OpCode::GreaterEqual:
            return "GREATER_EQUAL";
        case OpCode::ToInt:
            return "TO_INT";
        case OpCode::ToFloat:
            return "TO_FLOAT";
        case OpCode::ToBool:
            return "TO_BOOL";
        case OpCode::Jump:
            return "JUMP";
        case OpCode::JumpIfFalse:
            return "JUMP_IF_FALSE";
        case OpCode::JumpIfTrue:
            return "JUMP_IF_TRUE";
        case OpCode::Call:
            return "CALL";
        case OpCode::Print:
            return "PRINT";
        case OpCode::Return:
            return "RETURN";
        case OpCode::ReturnVoid:
            return "RETURN_VOID";
        case OpCode::MissingReturn:
            return "MISSING_RETURN";
    }
    return "UNKNOWN";
}

std::string disassemble_function(const FunctionChunk& fn,
                                 const BytecodeModule& module) {
    std::ostringstream out;
    out << ".function " << fn.name << " (";
    for (std::size_t idx = 0; idx < fn.param_types.size(); ++idx) {
        if (idx > 0) {
            out << ", ";
        }
        out << type_name(fn.param_types[idx]);
    }
    out << ") -> " << type_name(fn.return_type)
        << " (locals: " << fn.max_locals << ")\n";

    for (std::size_t ip = 0; ip < fn.code.size(); ++ip) {
        const SourceLocation loc =
            ip < fn.locations.size() ? fn.locations[ip] : SourceLocation{};
        format_instruction_line(out, ip, fn.code[ip], loc, fn, module);
    }
    return out.str();
}

std::string disassemble(const BytecodeModule& module) {
    std::ostringstream out;
    out << "; === Bytecode Module ===\n";
    format_constants_section(out, module);
    format_globals_section(out, module);

    if (module.init_function.has_value()) {
        out << disassemble_function(*module.init_function, module) << '\n';
    }
    for (std::size_t idx = 0; idx < module.functions.size(); ++idx) {
        out << disassemble_function(module.functions[idx], module);
        if (idx + 1 < module.functions.size()) {
            out << '\n';
        }
    }
    return out.str();
}

}  // namespace minicc
