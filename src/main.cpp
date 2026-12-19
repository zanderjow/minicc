#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "minicc/ast.h"
#include "minicc/bytecode.h"
#include "minicc/compiler.h"
#include "minicc/diagnostic.h"
#include "minicc/interpreter.h"
#include "minicc/lexer.h"
#include "minicc/parser.h"
#include "minicc/sema.h"
#include "minicc/token.h"
#include "minicc/vm.h"

namespace {

enum class CliMode : std::uint8_t {
    DumpAst,
    DumpTokens,
    Check,
    Run,
    Disasm,
    Vm,
};

struct CliOptions {
    bool show_help{false};
    bool print_result{false};
    CliMode mode{CliMode::DumpAst};
    std::optional<std::string_view> input_path;
};

[[nodiscard]] std::string read_stream(std::istream& input) {
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

void print_usage(std::ostream& out) {
    out << "Usage: minicc [--tokens | --ast | --dump-ast | --check | --run | "
           "--disasm | --vm] [--print-result] [source_file | -]\n"
        << "  --tokens        Run lexer and print tokens.\n"
        << "  --ast           Alias for --dump-ast.\n"
        << "  --dump-ast      Run lex/parse/sema and print the AST (default).\n"
        << "  --check         Run lex/parse/sema checks without printing AST.\n"
        << "  --run           Run lex/parse/sema and execute main().\n"
        << "  --disasm        Compile to bytecode and print disassembly.\n"
        << "  --vm            Compile to bytecode and execute on stack VM.\n"
        << "  --print-result  Print main() return value to stdout (requires "
           "--run or --vm).\n"
        << "  Reads source code from stdin when no file or '-' is given.\n";
}

[[nodiscard]] bool set_mode(CliOptions& options, bool& mode_specified,
                            CliMode new_mode) {
    if (mode_specified) {
        std::cerr << "Error: multiple mutually exclusive mode options "
                     "specified.\n";
        print_usage(std::cerr);
        return false;
    }
    options.mode = new_mode;
    mode_specified = true;
    return true;
}

[[nodiscard]] std::optional<CliMode> parse_mode_option(
    std::string_view arg) noexcept {
    if (arg == "--tokens") {
        return CliMode::DumpTokens;
    }
    if (arg == "--ast" || arg == "--dump-ast") {
        return CliMode::DumpAst;
    }
    if (arg == "--check") {
        return CliMode::Check;
    }
    if (arg == "--run") {
        return CliMode::Run;
    }
    if (arg == "--disasm") {
        return CliMode::Disasm;
    }
    if (arg == "--vm") {
        return CliMode::Vm;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<CliOptions> parse_cli_args(
    std::span<char*> args) {
    CliOptions options;
    bool mode_specified = false;
    for (std::size_t idx = 1; idx < args.size(); ++idx) {
        const std::string_view arg = args[idx];
        if (arg == "-h" || arg == "--help") {
            options.show_help = true;
            return options;
        }
        if (const auto parsed_mode = parse_mode_option(arg);
            parsed_mode.has_value()) {
            if (!set_mode(options, mode_specified, *parsed_mode)) {
                return std::nullopt;
            }
            continue;
        }
        if (arg == "--print-result") {
            options.print_result = true;
            continue;
        }
        if (arg.size() > 1 && arg.starts_with('-')) {
            std::cerr << "Error: unknown option '" << arg << "'.\n";
            print_usage(std::cerr);
            return std::nullopt;
        }
        if (options.input_path.has_value()) {
            std::cerr << "Error: unexpected extra argument '" << arg << "'.\n";
            print_usage(std::cerr);
            return std::nullopt;
        }
        options.input_path = arg;
    }
    if (options.print_result && options.mode != CliMode::Run &&
        options.mode != CliMode::Vm) {
        std::cerr << "Error: '--print-result' requires '--run' or '--vm'.\n";
        print_usage(std::cerr);
        return std::nullopt;
    }
    return options;
}

[[nodiscard]] std::optional<std::string> read_source(
    const CliOptions& options) {
    if (!options.input_path.has_value() || *options.input_path == "-") {
        return read_stream(std::cin);
    }

    std::ifstream file{std::string(*options.input_path)};
    if (!file.is_open()) {
        std::cerr << "Error: failed to open file '" << *options.input_path
                  << "'.\n";
        return std::nullopt;
    }
    return read_stream(file);
}

void dump_tokens(const std::vector<minicc::Token>& tokens, std::ostream& out) {
    for (const auto& token : tokens) {
        if (token.type == minicc::TokenType::Eof) {
            continue;
        }
        out << token.line << ':' << token.column << ' '
            << minicc::token_type_name(token.type) << " \"" << token.lexeme
            << '"';
        if (token.int_value.has_value()) {
            out << " (= " << *token.int_value << ')';
        }
        out << '\n';
    }
}

void print_diagnostics(const std::vector<minicc::Diagnostic>& diagnostics,
                       std::ostream& out) {
    for (const auto& diagnostic : diagnostics) {
        out << minicc::format_diagnostic(diagnostic) << '\n';
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    const auto options =
        parse_cli_args(std::span<char*>(argv, static_cast<std::size_t>(argc)));
    if (!options.has_value()) {
        return 1;
    }
    if (options->show_help) {
        print_usage(std::cout);
        return 0;
    }

    const auto source = read_source(*options);
    if (!source.has_value()) {
        return 1;
    }

    minicc::Lexer lexer(*source);
    const minicc::LexResult lex_result = lexer.tokenize();
    if (!lex_result.ok()) {
        print_diagnostics(lex_result.diagnostics, std::cerr);
        return 1;
    }

    if (options->mode == CliMode::DumpTokens) {
        dump_tokens(lex_result.tokens, std::cout);
        return 0;
    }

    const minicc::Parser parser(lex_result.tokens);
    const minicc::ParseResult parse_result = parser.parse();
    if (!parse_result.ok()) {
        print_diagnostics(parse_result.diagnostics, std::cerr);
        return 1;
    }

    const minicc::SemanticAnalyzer analyzer(*parse_result.program);
    const minicc::SemaResult sema_result = analyzer.analyze();
    if (!sema_result.ok()) {
        print_diagnostics(sema_result.diagnostics, std::cerr);
        return 1;
    }

    if (options->mode == CliMode::DumpAst) {
        std::cout << minicc::format_ast(*parse_result.program);
        return 0;
    }

    if (options->mode == CliMode::Run) {
        const minicc::Interpreter interpreter(
            *parse_result.program,
            minicc::InterpreterOptions{.output = &std::cout});
        const minicc::RunResult run_result = interpreter.run();
        if (!run_result.ok()) {
            print_diagnostics(run_result.diagnostics, std::cerr);
            return 1;
        }
        if (options->print_result && run_result.return_value.has_value() &&
            !run_result.return_value->is_void()) {
            std::cout << minicc::format_value(*run_result.return_value) << '\n';
        }
        return 0;
    }

    if (options->mode == CliMode::Disasm || options->mode == CliMode::Vm) {
        const minicc::BytecodeCompiler compiler(*parse_result.program);
        const minicc::CompileResult compile_result = compiler.compile();
        if (!compile_result.ok()) {
            print_diagnostics(compile_result.diagnostics, std::cerr);
            return 1;
        }
        if (options->mode == CliMode::Disasm) {
            std::cout << minicc::disassemble(*compile_result.module);
            return 0;
        }
        const minicc::VirtualMachine vm(
            *compile_result.module,
            minicc::InterpreterOptions{.output = &std::cout});
        const minicc::RunResult run_result = vm.run();
        if (!run_result.ok()) {
            print_diagnostics(run_result.diagnostics, std::cerr);
            return 1;
        }
        if (options->print_result && run_result.return_value.has_value() &&
            !run_result.return_value->is_void()) {
            std::cout << minicc::format_value(*run_result.return_value) << '\n';
        }
    }

    return 0;
}
