#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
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

class TestRunner {
public:
    void expect(bool condition, std::string_view message, int line) {
        if (!condition) {
            ++failures_;
            std::cerr << "[FAIL] line " << line << ": " << message << '\n';
        }
    }

    void expect_eq_str(std::string_view actual, std::string_view expected,
                       std::string_view label, int line) {
        if (actual != expected) {
            ++failures_;
            std::cerr << "[FAIL] line " << line << " (" << label << "):\n"
                      << "  expected:\n"
                      << expected << "\n  actual:\n"
                      << actual << '\n';
        }
    }

    [[nodiscard]] int failures() const noexcept { return failures_; }

private:
    int failures_{0};
};

[[nodiscard]] minicc::ParseResult parse_source(std::string_view source,
                                               TestRunner& runner, int line) {
    minicc::Lexer lexer(source);
    const minicc::LexResult lex = lexer.tokenize();
    runner.expect(lex.ok(), "source should lex cleanly", line);
    const minicc::Parser parser(lex.tokens);
    return parser.parse();
}

struct AnalyzedProgram {
    minicc::ParseResult parsed;
    minicc::SemaResult sema;
};

[[nodiscard]] AnalyzedProgram analyze_source(std::string_view source,
                                             TestRunner& runner, int line) {
    minicc::ParseResult parsed = parse_source(source, runner, line);
    runner.expect(parsed.ok(), "source should parse cleanly", line);
    minicc::SemaResult sema;
    if (parsed.ok()) {
        const minicc::SemanticAnalyzer analyzer(*parsed.program);
        sema = analyzer.analyze();
    }
    return AnalyzedProgram{
        .parsed = std::move(parsed),
        .sema = std::move(sema),
    };
}

[[nodiscard]] bool has_diagnostic_containing(
    const std::vector<minicc::Diagnostic>& diagnostics,
    std::string_view needle) {
    return std::ranges::any_of(
        diagnostics, [needle](const minicc::Diagnostic& diag) {
            return diag.message.find(needle) != std::string::npos;
        });
}

void test_lexer_tokens_and_operators(TestRunner& runner) {
    const std::string_view source =
        "struct if else while for break continue return true false int float "
        "bool void _id1\n"
        "+ - * / % ++ -- && || ! = += -= *= /= %= == != < <= > >=\n"
        ", ; ( ) [ ] { } .\n";

    minicc::Lexer lexer(source);
    const minicc::LexResult res = lexer.tokenize();
    runner.expect(res.ok(), "keywords/operators/delimiters should lex cleanly",
                  __LINE__);

    const std::vector<minicc::TokenType> expected = {
        minicc::TokenType::Struct,       minicc::TokenType::If,
        minicc::TokenType::Else,         minicc::TokenType::While,
        minicc::TokenType::For,          minicc::TokenType::Break,
        minicc::TokenType::Continue,     minicc::TokenType::Return,
        minicc::TokenType::True,         minicc::TokenType::False,
        minicc::TokenType::Type,         minicc::TokenType::Type,
        minicc::TokenType::Type,         minicc::TokenType::Type,
        minicc::TokenType::Id,           minicc::TokenType::Plus,
        minicc::TokenType::Minus,        minicc::TokenType::Star,
        minicc::TokenType::Div,          minicc::TokenType::Mod,
        minicc::TokenType::PlusPlus,     minicc::TokenType::MinusMinus,
        minicc::TokenType::And,          minicc::TokenType::Or,
        minicc::TokenType::Not,          minicc::TokenType::AssignOp,
        minicc::TokenType::PlusAssign,   minicc::TokenType::MinusAssign,
        minicc::TokenType::StarAssign,   minicc::TokenType::DivAssign,
        minicc::TokenType::ModAssign,    minicc::TokenType::Equal,
        minicc::TokenType::NotEqual,     minicc::TokenType::Less,
        minicc::TokenType::LessEqual,    minicc::TokenType::Greater,
        minicc::TokenType::GreaterEqual, minicc::TokenType::Comma,
        minicc::TokenType::Semi,         minicc::TokenType::Lp,
        minicc::TokenType::Rp,           minicc::TokenType::Lb,
        minicc::TokenType::Rb,           minicc::TokenType::Lc,
        minicc::TokenType::Rc,           minicc::TokenType::Dot,
        minicc::TokenType::Eof,
    };

    runner.expect(res.tokens.size() == expected.size(),
                  "token count should match", __LINE__);
    if (res.tokens.size() == expected.size()) {
        for (std::size_t idx = 0; idx < expected.size(); ++idx) {
            runner.expect(res.tokens[idx].type == expected[idx],
                          "token type mismatch at index " + std::to_string(idx),
                          __LINE__);
        }
    }
}

void test_lexer_string_literals(TestRunner& runner) {
    const std::string_view source =
        R"("hello" "line1\nline2\t\\\"" "a\rb\0c" "")";
    minicc::Lexer lexer(source);
    const minicc::LexResult res = lexer.tokenize();
    runner.expect(res.ok(), "valid string literals should lex cleanly",
                  __LINE__);
    runner.expect(res.tokens.size() == 5, "expected 4 strings + EOF", __LINE__);
    if (res.tokens.size() == 5) {
        runner.expect(res.tokens[0].type == minicc::TokenType::String &&
                          res.tokens[0].string_value == "hello",
                      "plain string literal mismatch", __LINE__);
        runner.expect(res.tokens[1].string_value == "line1\nline2\t\\\"",
                      "escaped string literal mismatch", __LINE__);
        const std::string expected_nul("a\rb\0c", 5);
        runner.expect(res.tokens[2].string_value == expected_nul,
                      "CR and NUL escape mismatch", __LINE__);
        runner.expect(res.tokens[3].string_value == "",
                      "empty string literal mismatch", __LINE__);
    }
}

void test_lexer_numbers_comments_and_whitespace(TestRunner& runner) {
    const std::string_view source =
        "\t0 42 010 077 0x1A 0Xff\r\n"
        "1.5 1. .5 1e3 1.2E-4 .5e+2\n"
        "/* block with / slash\n"
        "   across lines */ int ok // trailing comment at EOF";

    minicc::Lexer lexer(source);
    const minicc::LexResult res = lexer.tokenize();
    runner.expect(res.ok(), "numbers/comments/CRLF/tabs should lex cleanly",
                  __LINE__);

    runner.expect(res.tokens.size() == 15, "expected 15 tokens", __LINE__);
    if (res.tokens.size() == 15) {
        const std::vector<std::int64_t> expected_ints = {0, 42, 8, 63, 26, 255};
        for (std::size_t idx = 0; idx < expected_ints.size(); ++idx) {
            runner.expect(res.tokens[idx].type == minicc::TokenType::Int,
                          "expected INT token", __LINE__);
            runner.expect(res.tokens[idx].int_value == expected_ints[idx],
                          "integer value mismatch", __LINE__);
        }
        for (std::size_t idx = 6; idx < 12; ++idx) {
            runner.expect(res.tokens[idx].type == minicc::TokenType::Float,
                          "expected FLOAT token", __LINE__);
        }
        runner.expect(res.tokens[12].type == minicc::TokenType::Type &&
                          res.tokens[12].line == 4 &&
                          res.tokens[12].column == 20,
                      "block comment should advance line and column count",
                      __LINE__);
        runner.expect(res.tokens[13].type == minicc::TokenType::Id &&
                          res.tokens[13].lexeme == "ok",
                      "identifier after block comment should lex", __LINE__);
    }
}

void test_parser_baseline_valid_program(TestRunner& runner) {
    const std::string_view source =
        "int main()\n"
        "{\n"
        "    int a = 10;\n"
        "    int b = 010;\n"
        "    int c = 0x1A;\n"
        "    -(a);\n"
        "    return c;\n"
        "}\n";

    const minicc::ParseResult parsed = parse_source(source, runner, __LINE__);
    runner.expect(parsed.ok(), "valid program should parse cleanly", __LINE__);

    const std::string_view expected =
        "Program\n"
        "  FunctionDecl int main() (line 1)\n"
        "    BlockStmt (line 2)\n"
        "      VarDecl int a (line 3)\n"
        "        LiteralExpr 10 (line 3)\n"
        "      VarDecl int b (line 4)\n"
        "        LiteralExpr 8 (line 4)\n"
        "      VarDecl int c (line 5)\n"
        "        LiteralExpr 26 (line 5)\n"
        "      ExprStmt (line 6)\n"
        "        UnaryExpr - (line 6)\n"
        "          VarExpr a (line 6)\n"
        "      ReturnStmt (line 7)\n"
        "        VarExpr c (line 7)\n";

    if (parsed.ok()) {
        runner.expect_eq_str(minicc::format_ast(*parsed.program), expected,
                             "baseline valid program", __LINE__);
    }
}

void test_parser_empty_and_multi_function(TestRunner& runner) {
    {
        const minicc::ParseResult parsed = parse_source("", runner, __LINE__);
        runner.expect(parsed.ok(), "empty input should parse", __LINE__);
        if (parsed.ok()) {
            runner.expect_eq_str(minicc::format_ast(*parsed.program),
                                 "Program\n", "empty input AST", __LINE__);
        }
    }

    {
        const std::string_view source =
            "int f() { return 1; }\n"
            "float g() { }\n";
        const minicc::ParseResult parsed =
            parse_source(source, runner, __LINE__);
        runner.expect(parsed.ok(), "multi-function source should parse",
                      __LINE__);
        if (parsed.ok()) {
            runner.expect(parsed.program->declarations.size() == 2,
                          "expected 2 top-level functions", __LINE__);
        }
    }
}

void test_parser_operator_precedence_and_associativity(TestRunner& runner) {
    {
        const std::string_view source =
            "int main() {\n"
            "    a = b = 1 + 2 * 3 - 4 / 2;\n"
            "}\n";
        const minicc::ParseResult parsed =
            parse_source(source, runner, __LINE__);
        runner.expect(parsed.ok(), "arithmetic and assignment should parse",
                      __LINE__);

        const std::string_view expected =
            "Program\n"
            "  FunctionDecl int main() (line 1)\n"
            "    BlockStmt (line 1)\n"
            "      ExprStmt (line 2)\n"
            "        AssignExpr (line 2)\n"
            "          VarExpr a (line 2)\n"
            "          AssignExpr (line 2)\n"
            "            VarExpr b (line 2)\n"
            "            BinaryExpr - (line 2)\n"
            "              BinaryExpr + (line 2)\n"
            "                LiteralExpr 1 (line 2)\n"
            "                BinaryExpr * (line 2)\n"
            "                  LiteralExpr 2 (line 2)\n"
            "                  LiteralExpr 3 (line 2)\n"
            "              BinaryExpr / (line 2)\n"
            "                LiteralExpr 4 (line 2)\n"
            "                LiteralExpr 2 (line 2)\n";

        if (parsed.ok()) {
            runner.expect_eq_str(minicc::format_ast(*parsed.program), expected,
                                 "assign right-assoc and arithmetic precedence",
                                 __LINE__);
        }
    }

    {
        const std::string_view source =
            "int main() {\n"
            "    int r = a || b && c == d < e + !-f;\n"
            "}\n";
        const minicc::ParseResult parsed =
            parse_source(source, runner, __LINE__);
        runner.expect(parsed.ok(), "full precedence ladder should parse",
                      __LINE__);

        const std::string_view expected =
            "Program\n"
            "  FunctionDecl int main() (line 1)\n"
            "    BlockStmt (line 1)\n"
            "      VarDecl int r (line 2)\n"
            "        BinaryExpr || (line 2)\n"
            "          VarExpr a (line 2)\n"
            "          BinaryExpr && (line 2)\n"
            "            VarExpr b (line 2)\n"
            "            BinaryExpr == (line 2)\n"
            "              VarExpr c (line 2)\n"
            "              BinaryExpr < (line 2)\n"
            "                VarExpr d (line 2)\n"
            "                BinaryExpr + (line 2)\n"
            "                  VarExpr e (line 2)\n"
            "                  UnaryExpr ! (line 2)\n"
            "                    UnaryExpr - (line 2)\n"
            "                      VarExpr f (line 2)\n";

        if (parsed.ok()) {
            runner.expect_eq_str(minicc::format_ast(*parsed.program), expected,
                                 "full precedence ladder", __LINE__);
        }
    }
}

void test_parser_float_and_calls(TestRunner& runner) {
    const std::string_view source =
        "float calc(float x) {\n"
        "    return foo(x, bar(), (1.5 + 2.0) * 3);\n"
        "}\n";
    const minicc::ParseResult parsed = parse_source(source, runner, __LINE__);
    runner.expect(parsed.ok(), "float and call expressions should parse",
                  __LINE__);

    const std::string_view expected =
        "Program\n"
        "  FunctionDecl float calc(float x) (line 1)\n"
        "    BlockStmt (line 1)\n"
        "      ReturnStmt (line 2)\n"
        "        CallExpr foo (line 2)\n"
        "          VarExpr x (line 2)\n"
        "          CallExpr bar (line 2)\n"
        "          BinaryExpr * (line 2)\n"
        "            BinaryExpr + (line 2)\n"
        "              LiteralExpr 1.5 (line 2)\n"
        "              LiteralExpr 2.0 (line 2)\n"
        "            LiteralExpr 3 (line 2)\n";

    if (parsed.ok()) {
        runner.expect_eq_str(minicc::format_ast(*parsed.program), expected,
                             "float and nested call AST", __LINE__);
    }
}

void test_parser_control_flow_and_dangling_else(TestRunner& runner) {
    const std::string_view source =
        "int main() {\n"
        "    if (a) if (b) x = 1; else x = 2;\n"
        "    while (i < 10) {\n"
        "        i = i + 1;\n"
        "    }\n"
        "}\n";
    const minicc::ParseResult parsed = parse_source(source, runner, __LINE__);
    runner.expect(parsed.ok(), "if/else and while should parse", __LINE__);

    const std::string_view expected =
        "Program\n"
        "  FunctionDecl int main() (line 1)\n"
        "    BlockStmt (line 1)\n"
        "      IfStmt (line 2)\n"
        "        Condition\n"
        "          VarExpr a (line 2)\n"
        "        Then\n"
        "          IfStmt (line 2)\n"
        "            Condition\n"
        "              VarExpr b (line 2)\n"
        "            Then\n"
        "              ExprStmt (line 2)\n"
        "                AssignExpr (line 2)\n"
        "                  VarExpr x (line 2)\n"
        "                  LiteralExpr 1 (line 2)\n"
        "            Else\n"
        "              ExprStmt (line 2)\n"
        "                AssignExpr (line 2)\n"
        "                  VarExpr x (line 2)\n"
        "                  LiteralExpr 2 (line 2)\n"
        "      WhileStmt (line 3)\n"
        "        Condition\n"
        "          BinaryExpr < (line 3)\n"
        "            VarExpr i (line 3)\n"
        "            LiteralExpr 10 (line 3)\n"
        "        Body\n"
        "          BlockStmt (line 3)\n"
        "            ExprStmt (line 4)\n"
        "              AssignExpr (line 4)\n"
        "                VarExpr i (line 4)\n"
        "                BinaryExpr + (line 4)\n"
        "                  VarExpr i (line 4)\n"
        "                  LiteralExpr 1 (line 4)\n";

    if (parsed.ok()) {
        runner.expect_eq_str(minicc::format_ast(*parsed.program), expected,
                             "dangling else and while AST", __LINE__);
    }
}

void test_parser_declarations_and_mixed_blocks(TestRunner& runner) {
    const std::string_view source =
        "int g = 1, h;\n"
        "int sum(int a, int b) {\n"
        "    int x;\n"
        "    x = a + b;\n"
        "    int p = 1, q, r = 2;\n"
        "    { int nested = x; }\n"
        "    return x + p + r;\n"
        "}\n";
    const minicc::ParseResult parsed = parse_source(source, runner, __LINE__);
    runner.expect(parsed.ok(),
                  "globals, multi-decls, and mixed blocks should parse",
                  __LINE__);

    const std::string_view expected =
        "Program\n"
        "  VarDecl int g (line 1)\n"
        "    LiteralExpr 1 (line 1)\n"
        "  VarDecl int h (line 1)\n"
        "  FunctionDecl int sum(int a, int b) (line 2)\n"
        "    BlockStmt (line 2)\n"
        "      VarDecl int x (line 3)\n"
        "      ExprStmt (line 4)\n"
        "        AssignExpr (line 4)\n"
        "          VarExpr x (line 4)\n"
        "          BinaryExpr + (line 4)\n"
        "            VarExpr a (line 4)\n"
        "            VarExpr b (line 4)\n"
        "      VarDecl int p (line 5)\n"
        "        LiteralExpr 1 (line 5)\n"
        "      VarDecl int q (line 5)\n"
        "      VarDecl int r (line 5)\n"
        "        LiteralExpr 2 (line 5)\n"
        "      BlockStmt (line 6)\n"
        "        VarDecl int nested (line 6)\n"
        "          VarExpr x (line 6)\n"
        "      ReturnStmt (line 7)\n"
        "        BinaryExpr + (line 7)\n"
        "          BinaryExpr + (line 7)\n"
        "            VarExpr x (line 7)\n"
        "            VarExpr p (line 7)\n"
        "          VarExpr r (line 7)\n";

    if (parsed.ok()) {
        runner.expect_eq_str(minicc::format_ast(*parsed.program), expected,
                             "declarations and mixed block AST", __LINE__);
    }
}

void test_parser_phase41_constructs(TestRunner& runner) {
    const std::string_view source =
        "void show() {\n"
        "    int x = 1;\n"
        "    x += x *= 2 % 3;\n"
        "    int y = -x++ + ++x;\n"
        "    for (int i = 0; i < 5; i++) {\n"
        "        if (i == 2) continue;\n"
        "        if (i == 4) break;\n"
        "    }\n"
        "    print(\"v=\", y, true, false);\n"
        "    return;\n"
        "}\n";
    const minicc::ParseResult parsed = parse_source(source, runner, __LINE__);
    runner.expect(parsed.ok(), "Phase 4.1 constructs should parse cleanly",
                  __LINE__);

    const std::string_view expected =
        "Program\n"
        "  FunctionDecl void show() (line 1)\n"
        "    BlockStmt (line 1)\n"
        "      VarDecl int x (line 2)\n"
        "        LiteralExpr 1 (line 2)\n"
        "      ExprStmt (line 3)\n"
        "        AssignExpr += (line 3)\n"
        "          VarExpr x (line 3)\n"
        "          AssignExpr *= (line 3)\n"
        "            VarExpr x (line 3)\n"
        "            BinaryExpr % (line 3)\n"
        "              LiteralExpr 2 (line 3)\n"
        "              LiteralExpr 3 (line 3)\n"
        "      VarDecl int y (line 4)\n"
        "        BinaryExpr + (line 4)\n"
        "          UnaryExpr - (line 4)\n"
        "            UnaryExpr post++ (line 4)\n"
        "              VarExpr x (line 4)\n"
        "          UnaryExpr pre++ (line 4)\n"
        "            VarExpr x (line 4)\n"
        "      ForStmt (line 5)\n"
        "        Init\n"
        "          VarDecl int i (line 5)\n"
        "            LiteralExpr 0 (line 5)\n"
        "        Condition\n"
        "          BinaryExpr < (line 5)\n"
        "            VarExpr i (line 5)\n"
        "            LiteralExpr 5 (line 5)\n"
        "        Step\n"
        "          UnaryExpr post++ (line 5)\n"
        "            VarExpr i (line 5)\n"
        "        Body\n"
        "          BlockStmt (line 5)\n"
        "            IfStmt (line 6)\n"
        "              Condition\n"
        "                BinaryExpr == (line 6)\n"
        "                  VarExpr i (line 6)\n"
        "                  LiteralExpr 2 (line 6)\n"
        "              Then\n"
        "                ContinueStmt (line 6)\n"
        "            IfStmt (line 7)\n"
        "              Condition\n"
        "                BinaryExpr == (line 7)\n"
        "                  VarExpr i (line 7)\n"
        "                  LiteralExpr 4 (line 7)\n"
        "              Then\n"
        "                BreakStmt (line 7)\n"
        "      ExprStmt (line 9)\n"
        "        CallExpr print (line 9)\n"
        "          LiteralExpr \"v=\" (line 9)\n"
        "          VarExpr y (line 9)\n"
        "          LiteralExpr true (line 9)\n"
        "          LiteralExpr false (line 9)\n"
        "      ReturnStmt (line 10)\n";

    if (parsed.ok()) {
        runner.expect_eq_str(minicc::format_ast(*parsed.program), expected,
                             "Phase 4.1 AST", __LINE__);
    }
}

void test_lexical_errors(TestRunner& runner) {
    const std::vector<std::string_view> bad_inputs = {
        "int main() { @ }",
        "int a = 1 & 2;",
        "int a = 1 | 2;",
        "/* unterminated comment",
        "int a = 08;",
        "int a = 0x;",
        "float f = 1e+;",
        "int big = 99999999999999999999999999999;",
        "\"unterminated string",
        "\"bare\nnewline\"",
        R"("bad\qescape")",
    };

    for (const std::string_view input : bad_inputs) {
        minicc::Lexer lexer(input);
        const minicc::LexResult res = lexer.tokenize();
        runner.expect(!res.ok(),
                      "expected lexical error for input: " + std::string(input),
                      __LINE__);
        if (!res.diagnostics.empty()) {
            runner.expect(res.diagnostics.front().kind ==
                              minicc::DiagnosticKind::Lexical,
                          "diagnostic kind should be Lexical", __LINE__);
        }
    }
}

void test_syntactical_errors(TestRunner& runner) {
    {
        const std::string_view source =
            "int main() {\n"
            "    int a = 1\n"
            "    return a;\n"
            "}\n";
        const minicc::ParseResult parsed =
            parse_source(source, runner, __LINE__);
        runner.expect(!parsed.ok(), "missing semicolon should fail parsing",
                      __LINE__);
        if (!parsed.diagnostics.empty()) {
            runner.expect_eq_str(
                minicc::format_diagnostic(parsed.diagnostics.front()),
                "Error type (Syntactical) at line 3, col 5.",
                "missing semicolon diagnostic", __LINE__);
        }
    }

    {
        const std::string_view source = "int main() {\n";
        const minicc::ParseResult parsed =
            parse_source(source, runner, __LINE__);
        runner.expect(!parsed.ok(), "unclosed block should fail parsing",
                      __LINE__);
        if (!parsed.diagnostics.empty()) {
            runner.expect(parsed.diagnostics.front().kind ==
                              minicc::DiagnosticKind::Syntactical,
                          "unclosed block diagnostic kind", __LINE__);
        }
    }

    {
        const std::string_view source =
            "int main() {\n"
            "    int a = ;\n"
            "    if (a == 1 {\n"
            "        return a;\n"
            "    }\n"
            "}\n";
        const minicc::ParseResult parsed =
            parse_source(source, runner, __LINE__);
        runner.expect(!parsed.ok(),
                      "multiple syntax errors should fail parsing", __LINE__);
        runner.expect(parsed.diagnostics.size() >= 2,
                      "error recovery should report multiple diagnostics",
                      __LINE__);
        if (parsed.diagnostics.size() >= 2) {
            runner.expect(parsed.diagnostics[0].line == 2,
                          "first error should be at line 2", __LINE__);
            runner.expect(parsed.diagnostics[1].line == 3,
                          "second error should be at line 3", __LINE__);
        }
    }
}

void test_sema_type_inference_and_widening(TestRunner& runner) {
    const std::string_view source =
        "float widen_ret(int x) {\n"
        "    return x;\n"
        "}\n"
        "int main() {\n"
        "    int a = 1, b = 2;\n"
        "    float f = a + 2.5;\n"
        "    f = a;\n"
        "    int cmp = f == a;\n"
        "    int logic = (f && a) || !f;\n"
        "    float neg_f = -f;\n"
        "    int chain = a = b = 3;\n"
        "    if (f) {\n"
        "        while (neg_f) {\n"
        "            neg_f = 0;\n"
        "        }\n"
        "    }\n"
        "    return cmp + logic + chain;\n"
        "}\n";

    const AnalyzedProgram analyzed = analyze_source(source, runner, __LINE__);
    runner.expect(analyzed.sema.ok(),
                  "valid widening/numeric program should pass sema", __LINE__);
    if (!analyzed.parsed.ok()) {
        return;
    }

    const auto& main_fn =
        std::get<minicc::FunctionDecl>(analyzed.parsed.program->declarations[1]);
    const auto& body = std::get<minicc::BlockStmt>(main_fn.body->node);

    const auto& f_decl = std::get<minicc::VarDecl>(body.statements[2]->node);
    runner.expect(analyzed.sema.type_of(f_decl.initializer.get()) ==
                      minicc::TypeKind::Float,
                  "int + float should infer Float", __LINE__);

    const auto& cmp_decl = std::get<minicc::VarDecl>(body.statements[4]->node);
    runner.expect(analyzed.sema.type_of(cmp_decl.initializer.get()) ==
                      minicc::TypeKind::Bool,
                  "float == int should infer Bool", __LINE__);

    const auto& logic_decl =
        std::get<minicc::VarDecl>(body.statements[5]->node);
    runner.expect(analyzed.sema.type_of(logic_decl.initializer.get()) ==
                      minicc::TypeKind::Bool,
                  "logical ops on float/int should infer Bool", __LINE__);

    const auto& neg_f_decl =
        std::get<minicc::VarDecl>(body.statements[6]->node);
    runner.expect(analyzed.sema.type_of(neg_f_decl.initializer.get()) ==
                      minicc::TypeKind::Float,
                  "unary negate on float should infer Float", __LINE__);

    const auto& chain_decl =
        std::get<minicc::VarDecl>(body.statements[7]->node);
    runner.expect(analyzed.sema.type_of(chain_decl.initializer.get()) ==
                      minicc::TypeKind::Int,
                  "chained int assignment should infer Int", __LINE__);
}

void test_sema_scoping_and_shadowing(TestRunner& runner) {
    const std::string_view source =
        "int g = 10;\n"
        "int compute(int x) {\n"
        "    int y = g + x;\n"
        "    {\n"
        "        float x = x + 1.5;\n"
        "        int g = 2;\n"
        "        float local_sum = x + g;\n"
        "    }\n"
        "    int back_to_int = x + g;\n"
        "    return y + back_to_int;\n"
        "}\n";

    const AnalyzedProgram analyzed = analyze_source(source, runner, __LINE__);
    runner.expect(analyzed.sema.ok(),
                  "block shadowing and outer-init reference should pass sema",
                  __LINE__);
}

void test_sema_recursion_and_forward_calls(TestRunner& runner) {
    const std::string_view source =
        "int main() {\n"
        "    float r = add_f(fact(5), 2);\n"
        "    return is_even(4);\n"
        "}\n"
        "int fact(int n) {\n"
        "    if (n <= 1) return 1;\n"
        "    return n * fact(n - 1);\n"
        "}\n"
        "int is_even(int n) {\n"
        "    if (n == 0) return 1;\n"
        "    return is_odd(n - 1);\n"
        "}\n"
        "int is_odd(int n) {\n"
        "    if (n == 0) return 0;\n"
        "    return is_even(n - 1);\n"
        "}\n"
        "float add_f(float a, float b) {\n"
        "    return a + b;\n"
        "}\n";

    const AnalyzedProgram analyzed = analyze_source(source, runner, __LINE__);
    runner.expect(
        analyzed.sema.ok(),
        "direct recursion, mutual recursion, and forward calls should pass",
        __LINE__);
}

void test_sema_undeclared_and_redefinition_errors(TestRunner& runner) {
    {
        const std::string_view source =
            "int main() {\n"
            "    int x = x;\n"
            "    int y = ghost + 1;\n"
            "    return missing_fn(1);\n"
            "}\n";
        const AnalyzedProgram analyzed =
            analyze_source(source, runner, __LINE__);
        runner.expect(!analyzed.sema.ok(),
                      "undeclared identifiers should fail sema", __LINE__);
        runner.expect(analyzed.sema.diagnostics.size() == 3,
                      "poison type should prevent cascading diagnostics",
                      __LINE__);
        if (!analyzed.sema.diagnostics.empty()) {
            runner.expect(analyzed.sema.diagnostics.front().kind ==
                              minicc::DiagnosticKind::Semantic,
                          "diagnostic kind should be Semantic", __LINE__);
            runner.expect_eq_str(
                minicc::format_diagnostic(analyzed.sema.diagnostics.front()),
                "Error type (Semantic) at line 2, col 13: use of undeclared "
                "identifier 'x'.",
                "semantic diagnostic formatting with line and column",
                __LINE__);
        }
    }

    {
        const std::string_view source =
            "int dup = 1;\n"
            "int dup = 2;\n"
            "int f(int a, int a) {\n"
            "    int a = 3;\n"
            "    int local = 1;\n"
            "    int local = 2;\n"
            "    return a + local;\n"
            "}\n"
            "int f = 10;\n";
        const AnalyzedProgram analyzed =
            analyze_source(source, runner, __LINE__);
        runner.expect(!analyzed.sema.ok(),
                      "redefinitions should fail semantic analysis", __LINE__);
        runner.expect(has_diagnostic_containing(analyzed.sema.diagnostics,
                                                "redefinition of 'dup'"),
                      "should report duplicate global variable", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "redefinition of parameter 'a'"),
                      "should report duplicate parameter", __LINE__);
        runner.expect(has_diagnostic_containing(analyzed.sema.diagnostics,
                                                "redefinition of 'a'"),
                      "should reject local var redeclaring parameter",
                      __LINE__);
        runner.expect(has_diagnostic_containing(analyzed.sema.diagnostics,
                                                "redefinition of 'local'"),
                      "should report duplicate local variable", __LINE__);
        runner.expect(has_diagnostic_containing(analyzed.sema.diagnostics,
                                                "redefinition of 'f'"),
                      "should report global var colliding with function",
                      __LINE__);
    }
}

void test_sema_duplicate_function_preserves_first_signature(
    TestRunner& runner) {
    const std::string_view source =
        "int foo(int a) {\n"
        "    return a;\n"
        "}\n"
        "int foo(float b) {\n"
        "    return 0;\n"
        "}\n"
        "int main() {\n"
        "    int ok = foo(1);\n"
        "    int bad = foo(1.5);\n"
        "    return ok + bad;\n"
        "}\n";

    const AnalyzedProgram analyzed = analyze_source(source, runner, __LINE__);
    runner.expect(!analyzed.sema.ok(),
                  "duplicate function definition should fail sema", __LINE__);
    runner.expect(analyzed.sema.diagnostics.size() == 2,
                  "should report duplicate function once and narrowing call",
                  __LINE__);
    runner.expect(has_diagnostic_containing(analyzed.sema.diagnostics,
                                            "redefinition of function 'foo'"),
                  "should report duplicate function 'foo'", __LINE__);
    runner.expect(
        has_diagnostic_containing(
            analyzed.sema.diagnostics,
            "cannot convert argument 1 of type 'float' to parameter type "
            "'int'"),
        "calls should check against first registered signature of 'foo'",
        __LINE__);
}

void test_sema_type_and_lvalue_errors(TestRunner& runner) {
    const std::string_view source =
        "int helper(int p) {\n"
        "    return p;\n"
        "}\n"
        "int bad_returns() {\n"
        "    return;\n"
        "    return 1.5;\n"
        "}\n"
        "int main() {\n"
        "    int a = 1.5;\n"
        "    a = 2.5;\n"
        "    1 = a;\n"
        "    (a + 1) = 2;\n"
        "    helper = 1;\n"
        "    int v = a(1);\n"
        "    int w = helper();\n"
        "    int z = helper(1.5);\n"
        "    return a + v + w + z;\n"
        "}\n";

    const AnalyzedProgram analyzed = analyze_source(source, runner, __LINE__);
    runner.expect(!analyzed.sema.ok(),
                  "narrowing, lvalue, and call errors should fail sema",
                  __LINE__);
    runner.expect(
        has_diagnostic_containing(
            analyzed.sema.diagnostics,
            "missing return value in function returning 'int'"),
        "should reject empty return in int function", __LINE__);
    runner.expect(
        has_diagnostic_containing(
            analyzed.sema.diagnostics,
            "cannot convert return value of type 'float' to return type 'int'"),
        "should reject float return in int function", __LINE__);
    runner.expect(
        has_diagnostic_containing(
            analyzed.sema.diagnostics,
            "cannot initialize variable 'a' of type 'int' with value of type "
            "'float'"),
        "should reject float-to-int initialization", __LINE__);
    runner.expect(
        has_diagnostic_containing(
            analyzed.sema.diagnostics,
            "cannot assign value of type 'float' to variable of type 'int'"),
        "should reject float-to-int assignment", __LINE__);
    runner.expect(has_diagnostic_containing(analyzed.sema.diagnostics,
                                            "expression is not assignable"),
                  "should reject non-lvalue assignment", __LINE__);
    runner.expect(has_diagnostic_containing(
                      analyzed.sema.diagnostics,
                      "'helper' is a function, not a variable"),
                  "should reject assigning to function name", __LINE__);
    runner.expect(has_diagnostic_containing(analyzed.sema.diagnostics,
                                            "'a' is not a function"),
                  "should reject calling a variable", __LINE__);
    runner.expect(has_diagnostic_containing(
                      analyzed.sema.diagnostics,
                      "function 'helper' expects 1 argument(s), but got 0"),
                  "should reject wrong argument count", __LINE__);
    runner.expect(
        has_diagnostic_containing(
            analyzed.sema.diagnostics,
            "cannot convert argument 1 of type 'float' to parameter type "
            "'int'"),
        "should reject float-to-int argument narrowing", __LINE__);
}

void test_sema_builtin_print(TestRunner& runner) {
    const std::string_view valid_source =
        "int main() {\n"
        "    int r1 = print(42);\n"
        "    int r2 = print(3.5);\n"
        "    print(\"label:\", true, false, 1, 2.5);\n"
        "    return r1 + r2;\n"
        "}\n";
    const AnalyzedProgram valid = analyze_source(valid_source, runner, __LINE__);
    runner.expect(
        valid.sema.ok(),
        "builtin print should accept 1+ scalar/string args and return int",
        __LINE__);

    const std::string_view invalid_source =
        "void nop() {}\n"
        "int print(int x) { return x; }\n"
        "int main() {\n"
        "    print();\n"
        "    print(nop());\n"
        "    return 0;\n"
        "}\n";
    const AnalyzedProgram invalid =
        analyze_source(invalid_source, runner, __LINE__);
    runner.expect(!invalid.sema.ok(), "invalid print usage should fail sema",
                  __LINE__);
    runner.expect(has_diagnostic_containing(invalid.sema.diagnostics,
                                            "redefinition of function 'print'"),
                  "should reject redefining builtin print", __LINE__);
    runner.expect(has_diagnostic_containing(
                      invalid.sema.diagnostics,
                      "function 'print' expects at least 1 argument(s), but "
                      "got 0"),
                  "should reject print with 0 args", __LINE__);
    runner.expect(has_diagnostic_containing(
                      invalid.sema.diagnostics,
                      "builtin 'print' cannot print value of type 'void'"),
                  "should reject printing void", __LINE__);
}

void test_sema_phase41_rules(TestRunner& runner) {
    {
        const std::string_view valid_src =
            "void log_val(int x) {\n"
            "    if (x < 0) return;\n"
            "    print(\"x =\", x);\n"
            "}\n"
            "bool is_even(int n) { return n % 2 == 0; }\n"
            "int main() {\n"
            "    bool flag = 3.5;\n"
            "    int n = flag + true;\n"
            "    float f = flag;\n"
            "    n += 5;\n"
            "    n %= 4;\n"
            "    f += 1;\n"
            "    ++n;\n"
            "    n--;\n"
            "    ++f;\n"
            "    f--;\n"
            "    for (int i = 0, j = 10; i < j; i++) {\n"
            "        if (i % 2 == 0) continue;\n"
            "        if (i > 7) break;\n"
            "        log_val(i);\n"
            "    }\n"
            "    for (log_val(n); ; log_val(n)) break;\n"
            "    return is_even(n);\n"
            "}\n";
        const AnalyzedProgram analyzed =
            analyze_source(valid_src, runner, __LINE__);
        runner.expect(analyzed.sema.ok(),
                      "valid Phase 4.1 program should pass sema", __LINE__);
    }

    {
        const std::string_view invalid_src =
            "void v_global;\n"
            "void bad_fn(void p) {\n"
            "    return 1;\n"
            "}\n"
            "int main() {\n"
            "    void v_local;\n"
            "    int a = 1;\n"
            "    float f = 1.5;\n"
            "    bool b = true;\n"
            "    int m1 = f % 2;\n"
            "    int m2 = a % 2.0;\n"
            "    a += 1.5;\n"
            "    f %= 2;\n"
            "    ++b;\n"
            "    b--;\n"
            "    ++(a + 1);\n"
            "    int from_void = bad_fn(1);\n"
            "    if (bad_fn(1)) {}\n"
            "    int from_str = \"hi\";\n"
            "    int str_add = \"hi\" + 1;\n"
            "    for (int scoped = 0; scoped < 1; scoped++) {}\n"
            "    int leak = scoped;\n"
            "    break;\n"
            "    continue;\n"
            "    return 0;\n"
            "}\n";
        const AnalyzedProgram analyzed =
            analyze_source(invalid_src, runner, __LINE__);
        runner.expect(!analyzed.sema.ok(),
                      "invalid Phase 4.1 constructs should fail sema",
                      __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "cannot declare variable 'v_global' with type 'void'"),
                      "should reject global void variable", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "parameter 'p' cannot have type 'void'"),
                      "should reject void parameter", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "void function should not return a value"),
                      "should reject return expr in void function", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "cannot declare variable 'v_local' with type 'void'"),
                      "should reject local void variable", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "invalid operand types 'float' and 'int' for binary "
                          "'%'"),
                      "should reject float % int", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "invalid operand types 'int' and 'float' for binary "
                          "'%'"),
                      "should reject int % float", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "cannot assign value of type 'float' to variable of "
                          "type 'int'"),
                      "should reject int += float narrowing", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "invalid operand type 'bool' for unary 'pre++'"),
                      "should reject ++bool", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "invalid operand type 'bool' for unary 'post--'"),
                      "should reject bool--", __LINE__);
        runner.expect(has_diagnostic_containing(analyzed.sema.diagnostics,
                                                "expression is not assignable"),
                      "should reject ++ on non-lvalue", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "cannot initialize variable 'from_void' of type 'int' "
                          "with value of type 'void'"),
                      "should reject using void return as value", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "condition must have numeric or bool type, got 'void'"),
                      "should reject void in condition", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "cannot initialize variable 'from_str' of type 'int' "
                          "with value of type 'string'"),
                      "should reject assigning string to int", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "invalid operand types 'string' and 'int' for binary "
                          "'+'"),
                      "should reject arithmetic on string", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "use of undeclared identifier 'scoped'"),
                      "for-init variable should not leak out of for scope",
                      __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "break statement not within a loop"),
                      "should reject break outside loop", __LINE__);
        runner.expect(has_diagnostic_containing(
                          analyzed.sema.diagnostics,
                          "continue statement not within a loop"),
                      "should reject continue outside loop", __LINE__);
    }
}

struct ExecutedProgram {
    minicc::RunResult run;
    std::string output;
};

[[nodiscard]] ExecutedProgram execute_source(
    std::string_view source, TestRunner& runner, int line,
    minicc::InterpreterOptions options = {}) {
    const AnalyzedProgram analyzed = analyze_source(source, runner, line);
    runner.expect(analyzed.sema.ok(),
                  "source should pass sema before interpretation", line);
    std::ostringstream oss;
    options.output = &oss;
    minicc::RunResult run_result;
    if (analyzed.parsed.ok() && analyzed.sema.ok()) {
        const minicc::Interpreter interpreter(*analyzed.parsed.program,
                                              options);
        run_result = interpreter.run();
    }
    return ExecutedProgram{
        .run = std::move(run_result),
        .output = oss.str(),
    };
}

void test_interpreter_arithmetic_and_types(TestRunner& runner) {
    const std::string_view source =
        "int g;\n"
        "float gf;\n"
        "float widen(float x) { return x + 1; }\n"
        "int main() {\n"
        "    int a = 1 + 2 * 3 - 4 / 2;\n"
        "    int neg = -a;\n"
        "    int b = !0 + !5;\n"
        "    float f = a;\n"
        "    f = widen(a) + gf;\n"
        "    print(g);\n"
        "    print(neg);\n"
        "    print(b);\n"
        "    print(f);\n"
        "    return a + (f > 5.5) + (a == 5) + (a != 4) + (a <= 5) + (a >= 5);\n"
        "}\n";

    const ExecutedProgram exec = execute_source(source, runner, __LINE__);
    runner.expect(exec.run.ok(), "arithmetic program should run cleanly",
                  __LINE__);
    runner.expect(exec.run.return_value.has_value() &&
                      exec.run.return_value->is_int() &&
                      exec.run.return_value->as_int() == 10,
                  "main should return 10", __LINE__);
    runner.expect_eq_str(exec.output, "0\n-5\n1\n6\n",
                         "arithmetic print output", __LINE__);
}

void test_interpreter_short_circuit_and_control_flow(TestRunner& runner) {
    const std::string_view source =
        "int main() {\n"
        "    int safe_and = 0 && (1 / 0);\n"
        "    int safe_or = 1 || (1 / 0);\n"
        "    int sum = 0;\n"
        "    int i = 1;\n"
        "    while (i <= 5) {\n"
        "        if (i == 3) {\n"
        "            sum = sum + 100;\n"
        "        } else {\n"
        "            sum = sum + i;\n"
        "        }\n"
        "        i = i + 1;\n"
        "    }\n"
        "    print(safe_and);\n"
        "    print(safe_or);\n"
        "    return sum;\n"
        "}\n";

    const ExecutedProgram exec = execute_source(source, runner, __LINE__);
    runner.expect(exec.run.ok(), "short-circuit and control flow should succeed",
                  __LINE__);
    runner.expect(exec.run.return_value.has_value() &&
                      exec.run.return_value->as_int() == 112,
                  "sum should be 1 + 2 + 100 + 4 + 5 = 112", __LINE__);
    runner.expect_eq_str(exec.output, "0\n1\n", "short-circuit output",
                         __LINE__);
}

void test_interpreter_scoping_shadowing_and_globals(TestRunner& runner) {
    const std::string_view source =
        "int counter = 10;\n"
        "int bump() {\n"
        "    counter = counter + 5;\n"
        "    return counter;\n"
        "}\n"
        "int main() {\n"
        "    int x = 1;\n"
        "    {\n"
        "        int x = 20;\n"
        "        print(x);\n"
        "        {\n"
        "            int x = 300;\n"
        "            print(x);\n"
        "        }\n"
        "        print(x);\n"
        "    }\n"
        "    print(x);\n"
        "    print(bump());\n"
        "    return counter + x;\n"
        "}\n";

    const ExecutedProgram exec = execute_source(source, runner, __LINE__);
    runner.expect(exec.run.ok(), "scoping and globals should run cleanly",
                  __LINE__);
    runner.expect(exec.run.return_value.has_value() &&
                      exec.run.return_value->as_int() == 16,
                  "counter(15) + x(1) should equal 16", __LINE__);
    runner.expect_eq_str(exec.output, "20\n300\n20\n1\n15\n",
                         "shadowing and global output", __LINE__);
}

void test_interpreter_recursion_and_frame_isolation(TestRunner& runner) {
    const std::string_view source =
        "int is_even(int n) {\n"
        "    if (n == 0) return 1;\n"
        "    return is_odd(n - 1);\n"
        "}\n"
        "int is_odd(int n) {\n"
        "    if (n == 0) return 0;\n"
        "    return is_even(n - 1);\n"
        "}\n"
        "int fib(int n) {\n"
        "    if (n <= 1) return n;\n"
        "    return fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "int main() {\n"
        "    int f = fib(7);\n"
        "    print(f);\n"
        "    print(is_even(6));\n"
        "    print(is_odd(6));\n"
        "    return f;\n"
        "}\n";

    const ExecutedProgram exec = execute_source(source, runner, __LINE__);
    runner.expect(exec.run.ok(), "recursion and mutual recursion should succeed",
                  __LINE__);
    runner.expect(exec.run.return_value.has_value() &&
                      exec.run.return_value->as_int() == 13,
                  "fib(7) should be 13", __LINE__);
    runner.expect_eq_str(exec.output, "13\n1\n0\n", "recursion output",
                         __LINE__);
}

void test_interpreter_main_implicit_return_and_float_format(
    TestRunner& runner) {
    const std::string_view int_main_src =
        "int main() {\n"
        "    float z = -0.0;\n"
        "    print(z);\n"
        "    print(3.25);\n"
        "}\n";
    const ExecutedProgram int_exec =
        execute_source(int_main_src, runner, __LINE__);
    runner.expect(int_exec.run.ok(),
                  "int main() without explicit return should default to 0",
                  __LINE__);
    runner.expect(int_exec.run.return_value.has_value() &&
                      int_exec.run.return_value->is_int() &&
                      int_exec.run.return_value->as_int() == 0,
                  "main() implicit return value should be 0", __LINE__);
    runner.expect_eq_str(int_exec.output, "0\n3.25\n", "float format output",
                         __LINE__);

    const std::string_view float_main_src = "float main() { print(1); }\n";
    const ExecutedProgram float_exec =
        execute_source(float_main_src, runner, __LINE__);
    runner.expect(float_exec.run.ok(),
                  "float main() without explicit return should default to 0.0",
                  __LINE__);
    runner.expect(float_exec.run.return_value.has_value() &&
                      float_exec.run.return_value->is_float() &&
                      std::abs(float_exec.run.return_value->as_double()) < 1e-9,
                  "float main() implicit return value should be 0.0", __LINE__);
}

void test_interpreter_runtime_errors(TestRunner& runner) {
    {
        const std::string_view int_div_zero =
            "int main() { return 10 / (2 - 2); }\n";
        const ExecutedProgram exec =
            execute_source(int_div_zero, runner, __LINE__);
        runner.expect(!exec.run.ok(), "int div by zero should fail", __LINE__);
        runner.expect(
            has_diagnostic_containing(exec.run.diagnostics, "division by zero"),
            "should report division by zero for int", __LINE__);
        runner.expect(
            !exec.run.diagnostics.empty() &&
                exec.run.diagnostics[0].kind == minicc::DiagnosticKind::Runtime,
            "diagnostic kind should be Runtime", __LINE__);
    }

    {
        const std::string_view float_div_zero =
            "int main() { float x = 1.0 / 0.0; return 0; }\n";
        const ExecutedProgram exec =
            execute_source(float_div_zero, runner, __LINE__);
        runner.expect(!exec.run.ok(), "float div by zero should fail",
                      __LINE__);
        runner.expect(
            has_diagnostic_containing(exec.run.diagnostics, "division by zero"),
            "should report division by zero for float", __LINE__);
    }

    {
        const std::string_view missing_return =
            "int foo(int x) {\n"
            "    if (x > 0) return 1;\n"
            "}\n"
            "int main() { return foo(0); }\n";
        const ExecutedProgram exec =
            execute_source(missing_return, runner, __LINE__);
        runner.expect(!exec.run.ok(),
                      "non-main function falling off end should fail",
                      __LINE__);
        runner.expect(
            has_diagnostic_containing(
                exec.run.diagnostics,
                "control reaches end of function 'foo' without return"),
            "should report missing return in foo", __LINE__);
    }

    {
        const std::string_view no_main = "int helper() { return 1; }\n";
        const ExecutedProgram exec = execute_source(no_main, runner, __LINE__);
        runner.expect(!exec.run.ok(), "missing main should fail", __LINE__);
        runner.expect(has_diagnostic_containing(
                          exec.run.diagnostics,
                          "entry function 'main' not found"),
                      "should report missing main", __LINE__);
        if (!exec.run.diagnostics.empty()) {
            runner.expect_eq_str(
                minicc::format_diagnostic(exec.run.diagnostics[0]),
                "Error type (Runtime): entry function 'main' not found.",
                "locationless runtime diagnostic format", __LINE__);
        }
    }

    {
        const std::string_view main_with_params =
            "int main(int argc) { return argc; }\n";
        const ExecutedProgram exec =
            execute_source(main_with_params, runner, __LINE__);
        runner.expect(!exec.run.ok(), "main with parameters should fail",
                      __LINE__);
        runner.expect(has_diagnostic_containing(
                          exec.run.diagnostics,
                          "entry function 'main' must take no parameters"),
                      "should report main parameter error", __LINE__);
    }

    {
        const std::string_view inf_rec =
            "int boom(int n) { return boom(n + 1); }\n"
            "int main() { return boom(0); }\n";
        const ExecutedProgram exec = execute_source(
            inf_rec, runner, __LINE__,
            minicc::InterpreterOptions{.output = nullptr,
                                       .max_call_depth = 32,
                                       .max_steps = 100'000});
        runner.expect(!exec.run.ok(), "infinite recursion should fail",
                      __LINE__);
        runner.expect(has_diagnostic_containing(
                          exec.run.diagnostics,
                          "maximum call stack depth exceeded"),
                      "should report call stack depth limit", __LINE__);
    }

    {
        const std::string_view inf_loop =
            "int main() { while (1) { } return 0; }\n";
        const ExecutedProgram exec = execute_source(
            inf_loop, runner, __LINE__,
            minicc::InterpreterOptions{.output = nullptr,
                                       .max_call_depth = 64,
                                       .max_steps = 200});
        runner.expect(!exec.run.ok(), "infinite loop should hit step limit",
                      __LINE__);
        runner.expect(has_diagnostic_containing(
                          exec.run.diagnostics,
                          "execution step limit exceeded"),
                      "should report step limit exceeded", __LINE__);
    }

    {
        const std::string_view bad_return =
            "int main() {\n"
            "    int x = 1;\n"
            "    return 1.5;\n"
            "}\n";
        const minicc::ParseResult parsed =
            parse_source(bad_return, runner, __LINE__);
        runner.expect(parsed.ok(), "bad_return should parse cleanly", __LINE__);
        if (parsed.ok()) {
            const minicc::Interpreter interpreter(*parsed.program);
            const minicc::RunResult run = interpreter.run();
            runner.expect(!run.ok(),
                          "returning float from int function should fail",
                          __LINE__);
            runner.expect(
                has_diagnostic_containing(
                    run.diagnostics, "cannot narrow 'float' value to 'int'"),
                "should report float-to-int narrowing on return", __LINE__);
            if (!run.diagnostics.empty()) {
                runner.expect(run.diagnostics[0].line == 3,
                              "return narrowing error should point to line 3",
                              __LINE__);
                runner.expect(run.diagnostics[0].column == 5,
                              "return narrowing error should point to col 5",
                              __LINE__);
            }
        }
    }

    {
        const std::string_view mod_zero = "int main() { return 10 % 0; }\n";
        const ExecutedProgram exec =
            execute_source(mod_zero, runner, __LINE__);
        runner.expect(!exec.run.ok(), "int mod by zero should fail", __LINE__);
        runner.expect(
            has_diagnostic_containing(exec.run.diagnostics, "division by zero"),
            "should report division by zero for modulo", __LINE__);
    }

    {
        const std::string_view mod_overflow =
            "int main() {\n"
            "    int min_v = -9223372036854775807 - 1;\n"
            "    return min_v % -1;\n"
            "}\n";
        const ExecutedProgram exec =
            execute_source(mod_overflow, runner, __LINE__);
        runner.expect(!exec.run.ok(), "INT64_MIN % -1 should overflow",
                      __LINE__);
        runner.expect(
            has_diagnostic_containing(exec.run.diagnostics, "integer overflow"),
            "should report integer overflow for INT64_MIN % -1", __LINE__);
    }

    {
        const std::string_view inc_overflow =
            "int main() {\n"
            "    int max_v = 9223372036854775807;\n"
            "    ++max_v;\n"
            "    return 0;\n"
            "}\n";
        const ExecutedProgram exec =
            execute_source(inc_overflow, runner, __LINE__);
        runner.expect(!exec.run.ok(), "INT64_MAX++ should overflow", __LINE__);
        runner.expect(
            has_diagnostic_containing(exec.run.diagnostics, "integer overflow"),
            "should report integer overflow for ++INT64_MAX", __LINE__);
    }
}

void test_interpreter_phase41_features(TestRunner& runner) {
    const std::string_view source =
        "void announce(int n, bool ok) {\n"
        "    if (n < 0) return;\n"
        "    print(\"n =\", n, \"ok =\", ok);\n"
        "}\n"
        "int main() {\n"
        "    int x = 10;\n"
        "    x += 5;\n"
        "    x -= 3;\n"
        "    x *= 2;\n"
        "    x /= 4;\n"
        "    x %= 4;\n"
        "    int post = x++;\n"
        "    int pre = ++x;\n"
        "    int post_dec = x--;\n"
        "    int pre_dec = --x;\n"
        "    float fx = 1.5;\n"
        "    fx += 2;\n"
        "    float f_post = fx++;\n"
        "    float f_pre = --fx;\n"
        "    int sum = 0;\n"
        "    for (int i = 1; i <= 10; i++) {\n"
        "        if (i % 2 == 0) continue;\n"
        "        if (i > 7) break;\n"
        "        int shadow = i;\n"
        "        {\n"
        "            int i = shadow * 10;\n"
        "            sum += i;\n"
        "        }\n"
        "        sum += i;\n"
        "    }\n"
        "    bool b1 = true;\n"
        "    bool b2 = 0.0;\n"
        "    bool b3 = -2.5;\n"
        "    announce(-1, false);\n"
        "    announce(sum, b1 && !b2 && b3);\n"
        "    print(\"ops:\", post, pre, post_dec, pre_dec, f_post, f_pre);\n"
        "    return sum + b1 + b3;\n"
        "}\n";

    const ExecutedProgram exec = execute_source(source, runner, __LINE__);
    runner.expect(exec.run.ok(), "Phase 4.1 execution should succeed",
                  __LINE__);
    // odd i in [1..7]: 1,3,5,7 -> sum of (10*i + i) = 11 * 16 = 176
    // b1 = true (1), b3 = true (1) -> return 178
    runner.expect(exec.run.return_value.has_value() &&
                      exec.run.return_value->is_int() &&
                      exec.run.return_value->as_int() == 178,
                  "main should return 178", __LINE__);
    // x starts 10 -> +5=15 -> -3=12 -> *2=24 -> /4=6 -> %4=2
    // post=2 (x=3), pre=4 (x=4), post_dec=4 (x=3), pre_dec=2 (x=2)
    // fx starts 1.5 -> +2=3.5 -> f_post=3.5 (fx=4.5) -> f_pre=3.5 (fx=3.5)
    runner.expect_eq_str(exec.output,
                         "n = 176 ok = true\n"
                         "ops: 2 4 4 2 3.5 3.5\n",
                         "Phase 4.1 print output", __LINE__);
}

void test_interpreter_for_empty_clauses_and_while_break_continue(
    TestRunner& runner) {
    const std::string_view source =
        "int main() {\n"
        "    int i = 0;\n"
        "    int total = 0;\n"
        "    for (;;) {\n"
        "        i++;\n"
        "        if (i == 3) continue;\n"
        "        if (i > 5) break;\n"
        "        total += i;\n"
        "    }\n"
        "    int w = 0;\n"
        "    while (w < 10) {\n"
        "        w++;\n"
        "        if (w % 2 == 1) continue;\n"
        "        total += w;\n"
        "        if (w == 6) break;\n"
        "    }\n"
        "    return total;\n"
        "}\n";

    const ExecutedProgram exec = execute_source(source, runner, __LINE__);
    runner.expect(exec.run.ok(),
                  "empty for clauses and while break/continue should run",
                  __LINE__);
    // for: 1 + 2 + 4 + 5 = 12; while: 2 + 4 + 6 = 12; total = 24
    runner.expect(exec.run.return_value.has_value() &&
                      exec.run.return_value->as_int() == 24,
                  "total should be 24", __LINE__);
}

void run_lexer_suite(TestRunner& runner) {
    test_lexer_tokens_and_operators(runner);
    test_lexer_string_literals(runner);
    test_lexer_numbers_comments_and_whitespace(runner);
}

void run_parser_suite(TestRunner& runner) {
    test_parser_baseline_valid_program(runner);
    test_parser_empty_and_multi_function(runner);
    test_parser_operator_precedence_and_associativity(runner);
    test_parser_float_and_calls(runner);
    test_parser_control_flow_and_dangling_else(runner);
    test_parser_declarations_and_mixed_blocks(runner);
    test_parser_phase41_constructs(runner);
}

void run_sema_suite(TestRunner& runner) {
    test_sema_type_inference_and_widening(runner);
    test_sema_scoping_and_shadowing(runner);
    test_sema_recursion_and_forward_calls(runner);
    test_sema_undeclared_and_redefinition_errors(runner);
    test_sema_duplicate_function_preserves_first_signature(runner);
    test_sema_type_and_lvalue_errors(runner);
    test_sema_builtin_print(runner);
    test_sema_phase41_rules(runner);
}

void run_interpreter_suite(TestRunner& runner) {
    test_interpreter_arithmetic_and_types(runner);
    test_interpreter_short_circuit_and_control_flow(runner);
    test_interpreter_scoping_shadowing_and_globals(runner);
    test_interpreter_recursion_and_frame_isolation(runner);
    test_interpreter_main_implicit_return_and_float_format(runner);
    test_interpreter_phase41_features(runner);
    test_interpreter_for_empty_clauses_and_while_break_continue(runner);
    test_interpreter_runtime_errors(runner);
}

void expect_vm_matches_interpreter(
    std::string_view source, std::string_view label, TestRunner& runner,
    int line, minicc::InterpreterOptions options = {}) {
    const AnalyzedProgram analyzed = analyze_source(source, runner, line);
    runner.expect(analyzed.sema.ok(),
                  std::string(label) + ": source should pass sema", line);
    if (!analyzed.parsed.ok() || !analyzed.sema.ok()) {
        return;
    }

    std::ostringstream interp_out;
    minicc::InterpreterOptions interp_opts = options;
    interp_opts.output = &interp_out;
    const minicc::Interpreter interpreter(*analyzed.parsed.program, interp_opts);
    const minicc::RunResult interp_res = interpreter.run();

    const minicc::BytecodeCompiler compiler(*analyzed.parsed.program);
    const minicc::CompileResult compiled = compiler.compile();
    runner.expect(compiled.ok(),
                  std::string(label) + ": source should compile cleanly", line);
    if (!compiled.ok()) {
        return;
    }

    std::ostringstream vm_out;
    minicc::InterpreterOptions vm_opts = options;
    vm_opts.output = &vm_out;
    const minicc::VirtualMachine vm(*compiled.module, vm_opts);
    const minicc::RunResult vm_res = vm.run();

    runner.expect(vm_res.ok() == interp_res.ok(),
                  std::string(label) + ": VM/Interpreter ok() mismatch", line);
    runner.expect_eq_str(vm_out.str(), interp_out.str(),
                         std::string(label) + " output", line);

    if (interp_res.ok() && vm_res.ok()) {
        runner.expect(vm_res.return_value == interp_res.return_value,
                      std::string(label) +
                          ": VM/Interpreter return_value mismatch",
                      line);
        return;
    }

    runner.expect(vm_res.diagnostics.size() == interp_res.diagnostics.size(),
                  std::string(label) + ": diagnostic count mismatch", line);
    if (!vm_res.diagnostics.empty() && !interp_res.diagnostics.empty()) {
        runner.expect(vm_res.diagnostics[0].kind ==
                          minicc::DiagnosticKind::Runtime,
                      std::string(label) + ": VM diagnostic should be Runtime",
                      line);
        runner.expect_eq_str(vm_res.diagnostics[0].message,
                             interp_res.diagnostics[0].message,
                             std::string(label) + " diagnostic message", line);
    }
}

void test_vm_disassembly_and_structure(TestRunner& runner) {
    const std::string_view source =
        "int counter = 1;\n"
        "int add_one(int x) {\n"
        "    return x + counter;\n"
        "}\n"
        "int main() {\n"
        "    print(\"val\", add_one(41));\n"
        "    return 0;\n"
        "}\n";

    const AnalyzedProgram analyzed = analyze_source(source, runner, __LINE__);
    runner.expect(analyzed.sema.ok(), "disasm sample should pass sema",
                  __LINE__);
    if (!analyzed.parsed.ok() || !analyzed.sema.ok()) {
        return;
    }
    const minicc::BytecodeCompiler compiler(*analyzed.parsed.program);
    const minicc::CompileResult compiled = compiler.compile();
    runner.expect(compiled.ok(), "disasm sample should compile", __LINE__);
    if (!compiled.ok()) {
        return;
    }
    const std::string dis = minicc::disassemble(*compiled.module);
    runner.expect(dis.find(".constants") != std::string::npos,
                  "disassembly should contain .constants", __LINE__);
    runner.expect(dis.find(".globals") != std::string::npos,
                  "disassembly should contain .globals", __LINE__);
    runner.expect(dis.find(".function <init>") != std::string::npos,
                  "disassembly should contain <init>", __LINE__);
    runner.expect(dis.find(".function add_one") != std::string::npos,
                  "disassembly should contain add_one", __LINE__);
    runner.expect(dis.find(".function main") != std::string::npos,
                  "disassembly should contain main", __LINE__);
    runner.expect(dis.find("STORE_GLOBAL") != std::string::npos,
                  "disassembly should contain STORE_GLOBAL", __LINE__);
    runner.expect(dis.find("CALL") != std::string::npos,
                  "disassembly should contain CALL", __LINE__);
    runner.expect(dis.find("PRINT") != std::string::npos,
                  "disassembly should contain PRINT", __LINE__);
    runner.expect(dis.find("string \"val\"") != std::string::npos,
                  "disassembly should show escaped string constant", __LINE__);

    const std::string_view no_main = "int helper(int a) { return a * 2; }\n";
    const AnalyzedProgram no_main_analyzed =
        analyze_source(no_main, runner, __LINE__);
    if (no_main_analyzed.parsed.ok() && no_main_analyzed.sema.ok()) {
        const minicc::BytecodeCompiler nm_compiler(*no_main_analyzed.parsed.program);
        const minicc::CompileResult nm_compiled = nm_compiler.compile();
        runner.expect(nm_compiled.ok(),
                      "library module without main should compile for disasm",
                      __LINE__);
        if (nm_compiled.ok()) {
            const std::string nm_dis = minicc::disassemble(*nm_compiled.module);
            runner.expect(nm_dis.find(".function <init>") == std::string::npos,
                          "module without globals should omit <init>",
                          __LINE__);
            runner.expect(nm_dis.find("MISSING_RETURN") != std::string::npos,
                          "non-void function epilogue should emit "
                          "MISSING_RETURN",
                          __LINE__);
        }
    }
}

void test_vm_differential_arithmetic_and_types(TestRunner& runner) {
    const std::string_view source =
        "int gx = 10;\n"
        "int mutate_gx() {\n"
        "    gx += 7;\n"
        "    return 5;\n"
        "}\n"
        "int main() {\n"
        "    int a = 1 + 2 * 3 - 4 / 2 + 17 % 5;\n"
        "    int neg = -a;\n"
        "    int b = !0 + !5 + true + false;\n"
        "    float z = -0.0;\n"
        "    float f = a;\n"
        "    f += 2;\n"
        "    f -= 0.5;\n"
        "    f *= 2;\n"
        "    f /= 3;\n"
        "    int x = 10;\n"
        "    x += 5;\n"
        "    x -= 3;\n"
        "    x *= 2;\n"
        "    x /= 4;\n"
        "    x %= 4;\n"
        "    int p1 = x++;\n"
        "    int p2 = ++x;\n"
        "    int p3 = x--;\n"
        "    int p4 = --x;\n"
        "    float fp1 = f++;\n"
        "    float fp2 = --f;\n"
        "    gx += mutate_gx();\n"
        "    int c1 = 0;\n"
        "    int c2 = 0;\n"
        "    int c3 = c1 = c2 = 9;\n"
        "    bool cmp = (a == 7) && (a != 6) && (a < 8) && (a <= 7) && "
        "(a > 6) && (a >= 7);\n"
        "    bool b_from_f = -2.5;\n"
        "    bool b_from_z = z;\n"
        "    print(z, a, neg, b, gx, c1, c2, c3, cmp, b_from_f, b_from_z);\n"
        "    print(p1, p2, p3, p4, fp1, fp2);\n"
        "    return gx + p1 + p2 + p3 + p4 + cmp + b_from_f + (!b_from_z);\n"
        "}\n";
    expect_vm_matches_interpreter(source, "arithmetic and types", runner,
                                  __LINE__);
}

void test_vm_differential_control_flow_and_short_circuit(TestRunner& runner) {
    const std::string_view source =
        "int side_effect = 0;\n"
        "bool bump() {\n"
        "    side_effect++;\n"
        "    return true;\n"
        "}\n"
        "int main() {\n"
        "    bool s1 = 0 && (1 / 0) && bump();\n"
        "    bool s2 = 1 || (1 / 0) || bump();\n"
        "    bool s3 = 1 && 2.5;\n"
        "    bool s4 = 0 || 3.5;\n"
        "    int total = 0;\n"
        "    if (s1) total += 1000; else if (s2) total += 10;\n"
        "    int i = 0;\n"
        "    while (i < 10) {\n"
        "        i++;\n"
        "        if (i % 2 == 1) continue;\n"
        "        total += i;\n"
        "        if (i == 6) break;\n"
        "    }\n"
        "    for (int j = 0; j < 6; j++) {\n"
        "        if (j == 2) continue;\n"
        "        for (int k = 0; k < 4; k++) {\n"
        "            if (k == 1) continue;\n"
        "            if (k == 3) break;\n"
        "            total += j * 10 + k;\n"
        "        }\n"
        "    }\n"
        "    int u = 0;\n"
        "    for (;;) {\n"
        "        u++;\n"
        "        if (u == 2) continue;\n"
        "        if (u > 4) break;\n"
        "        total += u;\n"
        "    }\n"
        "    print(s1, s2, s3, s4, side_effect, total);\n"
        "    return total + side_effect;\n"
        "}\n";
    expect_vm_matches_interpreter(source, "control flow and short circuit",
                                  runner, __LINE__);
}

void test_vm_differential_scoping_slots_and_globals(TestRunner& runner) {
    const std::string_view source =
        "int seed() { return 10; }\n"
        "int g1 = seed();\n"
        "int g2 = g1 * 2;\n"
        "int g3;\n"
        "int main() {\n"
        "    int x = 1;\n"
        "    float acc = 0.0;\n"
        "    {\n"
        "        float x = x + 1.5;\n"
        "        acc += x;\n"
        "        int g1 = 99;\n"
        "        print(x, g1);\n"
        "    }\n"
        "    {\n"
        "        int reused = 42;\n"
        "        print(reused);\n"
        "    }\n"
        "    {\n"
        "        int reused2 = 7;\n"
        "        print(reused2);\n"
        "    }\n"
        "    int reset_sum = 0;\n"
        "    for (int i = 0; i < 3; i++) {\n"
        "        int fresh;\n"
        "        fresh += 1;\n"
        "        {\n"
        "            int i = fresh * 10;\n"
        "            reset_sum += i;\n"
        "        }\n"
        "        reset_sum += fresh + i;\n"
        "    }\n"
        "    print(x, g1, g2, g3, acc, reset_sum);\n"
        "    return g1 + g2 + g3 + reset_sum + x;\n"
        "}\n";
    expect_vm_matches_interpreter(source, "scoping, slots, and globals", runner,
                                  __LINE__);
}

void test_vm_differential_functions_and_recursion(TestRunner& runner) {
    const std::string_view recursive_src =
        "int fib(int n) {\n"
        "    if (n <= 1) return n;\n"
        "    return fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "int is_even(int n) {\n"
        "    if (n == 0) return 1;\n"
        "    return is_odd(n - 1);\n"
        "}\n"
        "int is_odd(int n) {\n"
        "    if (n == 0) return 0;\n"
        "    return is_even(n - 1);\n"
        "}\n"
        "void log_line(int id, float v, bool ok) {\n"
        "    if (id < 0) return;\n"
        "    print(\"id\\t=\", id, \"v=\", v, \"ok=\", ok);\n"
        "}\n"
        "int main() {\n"
        "    int f = fib(8);\n"
        "    log_line(-1, 0.0, false);\n"
        "    log_line(f, 3.5, is_even(6) && !is_odd(6));\n"
        "    return f + is_even(4) + is_odd(5);\n"
        "}\n";
    expect_vm_matches_interpreter(recursive_src, "functions and recursion",
                                  runner, __LINE__);

    expect_vm_matches_interpreter("int main() { print(1); }\n",
                                  "int main implicit return", runner, __LINE__);
    expect_vm_matches_interpreter("float main() { print(2); }\n",
                                  "float main implicit return", runner,
                                  __LINE__);
    expect_vm_matches_interpreter("bool main() { print(3); }\n",
                                  "bool main implicit return", runner,
                                  __LINE__);
    expect_vm_matches_interpreter("void main() { print(\"void\"); }\n",
                                  "void main implicit return", runner,
                                  __LINE__);

    const std::string_view primes_src =
        "bool is_prime(int n) {\n"
        "    if (n < 2) return false;\n"
        "    if (n == 2) return true;\n"
        "    if (n % 2 == 0) return false;\n"
        "    for (int d = 3; d * d <= n; d += 2) {\n"
        "        if (n % d == 0) return false;\n"
        "    }\n"
        "    return true;\n"
        "}\n"
        "void report_prime(int index, int value) {\n"
        "    print(\"prime\", index, \"=\", value);\n"
        "}\n"
        "int main() {\n"
        "    int count = 0;\n"
        "    int sum = 0;\n"
        "    for (int n = 2; n <= 30; n++) {\n"
        "        if (!is_prime(n)) continue;\n"
        "        ++count;\n"
        "        sum += n;\n"
        "        report_prime(count, n);\n"
        "        if (count == 10) break;\n"
        "    }\n"
        "    print(\"total count:\", count, \"sum:\", sum, \"done:\", "
        "count == 10);\n"
        "    return count;\n"
        "}\n";
    expect_vm_matches_interpreter(primes_src, "primes end-to-end", runner,
                                  __LINE__);
}

void test_vm_differential_runtime_errors(TestRunner& runner) {
    expect_vm_matches_interpreter("int main() { return 10 / (2 - 2); }\n",
                                  "int div by zero", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int main() { float x = 1.0 / 0.0; return 0; }\n", "float div by zero",
        runner, __LINE__);
    expect_vm_matches_interpreter("int main() { return 10 % 0; }\n",
                                  "int mod by zero", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int main() { int m = 9223372036854775807; return m + 1; }\n",
        "int add overflow", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int main() { int m = -9223372036854775807 - 1; return m - 1; }\n",
        "int sub overflow", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int main() { int m = 9223372036854775807; return m * 2; }\n",
        "int mul overflow", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int main() { int m = -9223372036854775807 - 1; return m / -1; }\n",
        "int div overflow", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int main() { int m = -9223372036854775807 - 1; return m % -1; }\n",
        "int mod overflow", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int main() { int m = -9223372036854775807 - 1; return -m; }\n",
        "int negate overflow", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int main() { int m = 9223372036854775807; ++m; return 0; }\n",
        "int pre-inc overflow", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int main() { int m = -9223372036854775807 - 1; --m; return 0; }\n",
        "int pre-dec overflow", runner, __LINE__);
    expect_vm_matches_interpreter("int helper() { return 1; }\n",
                                  "missing main", runner, __LINE__);
    expect_vm_matches_interpreter("int main(int argc) { return argc; }\n",
                                  "main with params", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int foo(int x) {\n"
        "    if (x > 0) return 1;\n"
        "}\n"
        "int main() { return foo(0); }\n",
        "missing return in non-void function", runner, __LINE__);
    expect_vm_matches_interpreter(
        "int boom(int n) { return boom(n + 1); }\n"
        "int main() { return boom(0); }\n",
        "max call depth exceeded", runner, __LINE__,
        minicc::InterpreterOptions{
            .output = nullptr, .max_call_depth = 32, .max_steps = 100'000});
    expect_vm_matches_interpreter(
        "int main() { while (1) { } return 0; }\n", "max steps exceeded",
        runner, __LINE__,
        minicc::InterpreterOptions{
            .output = nullptr, .max_call_depth = 64, .max_steps = 200});

    // Un-sema'd runtime narrowing error should match line and column.
    const std::string_view bad_return =
        "int main() {\n"
        "    int x = 1;\n"
        "    return 1.5;\n"
        "}\n";
    const minicc::ParseResult parsed =
        parse_source(bad_return, runner, __LINE__);
    if (parsed.ok()) {
        const minicc::BytecodeCompiler compiler(*parsed.program);
        const minicc::CompileResult compiled = compiler.compile();
        runner.expect(compiled.ok(), "un-sema'd bad_return should compile",
                      __LINE__);
        if (compiled.ok()) {
            const minicc::VirtualMachine vm(*compiled.module);
            const minicc::RunResult vm_run = vm.run();
            runner.expect(!vm_run.ok(),
                          "VM should reject float-to-int return narrowing",
                          __LINE__);
            if (!vm_run.diagnostics.empty()) {
                runner.expect_eq_str(
                    vm_run.diagnostics[0].message,
                    "cannot narrow 'float' value to 'int'",
                    "VM return narrowing message", __LINE__);
                runner.expect(vm_run.diagnostics[0].line == 3,
                              "VM narrowing error line should be 3", __LINE__);
                runner.expect(vm_run.diagnostics[0].column == 5,
                              "VM narrowing error col should be 5", __LINE__);
            }
        }
    }
}

void test_vm_review_edge_cases(TestRunner& runner) {
    // Global initializer calling a function must not consume a user call frame.
    expect_vm_matches_interpreter(
        "int f() { return 7; }\n"
        "int g = f();\n"
        "int main() { return g; }\n",
        "global init call with max_call_depth = 1", runner, __LINE__,
        minicc::InterpreterOptions{
            .output = nullptr, .max_call_depth = 1, .max_steps = 10'000});

    // for (;;) without condition or step should still report source location.
    const std::string_view bare_for =
        "int main() {\n"
        "    for (;;) {}\n"
        "    return 0;\n"
        "}\n";
    const AnalyzedProgram bare_for_analyzed =
        analyze_source(bare_for, runner, __LINE__);
    if (bare_for_analyzed.parsed.ok() && bare_for_analyzed.sema.ok()) {
        const minicc::BytecodeCompiler compiler(*bare_for_analyzed.parsed.program);
        const minicc::CompileResult compiled = compiler.compile();
        runner.expect(compiled.ok(), "bare for loop should compile", __LINE__);
        if (compiled.ok()) {
            const minicc::VirtualMachine vm(
                *compiled.module,
                minicc::InterpreterOptions{.output = nullptr,
                                           .max_call_depth = 64,
                                           .max_steps = 50});
            const minicc::RunResult res = vm.run();
            runner.expect(!res.ok(), "bare for loop should hit step limit",
                          __LINE__);
            if (!res.diagnostics.empty()) {
                runner.expect_eq_str(res.diagnostics[0].message,
                                     "execution step limit exceeded",
                                     "bare for step limit message", __LINE__);
                runner.expect(res.diagnostics[0].line > 0 &&
                                  res.diagnostics[0].column > 0,
                              "bare for step limit should preserve location",
                              __LINE__);
            }
        }
    }

    // Crafted bytecode: POP on empty operand stack with 1 local slot must fail.
    {
        minicc::BytecodeModule mod;
        minicc::FunctionChunk fn;
        fn.name = "main";
        fn.return_type = minicc::TypeKind::Void;
        fn.max_locals = 1;
        fn.line = 1;
        fn.column = 1;
        (void)fn.emit(minicc::OpCode::Pop, 0, 1, 1);
        (void)fn.emit(minicc::OpCode::ReturnVoid, 0, 1, 1);
        mod.functions.push_back(std::move(fn));
        mod.main_function_id = 0;

        const minicc::VirtualMachine vm(mod);
        const minicc::RunResult res = vm.run();
        runner.expect(!res.ok(), "POP with no operands must fail underflow",
                      __LINE__);
        if (!res.diagnostics.empty()) {
            runner.expect_eq_str(res.diagnostics[0].message, "stack underflow",
                                 "operand stack underflow message", __LINE__);
        }
    }

    // Crafted bytecode: jump target == code.size() must fail immediately.
    {
        minicc::BytecodeModule mod;
        minicc::FunctionChunk fn;
        fn.name = "main";
        fn.return_type = minicc::TypeKind::Void;
        fn.line = 1;
        fn.column = 1;
        (void)fn.emit(minicc::OpCode::Jump, 2, 1, 1);
        (void)fn.emit(minicc::OpCode::ReturnVoid, 0, 1, 1);
        mod.functions.push_back(std::move(fn));
        mod.main_function_id = 0;

        const minicc::VirtualMachine vm(mod);
        const minicc::RunResult res = vm.run();
        runner.expect(!res.ok(), "jump target == code.size() must fail",
                      __LINE__);
        if (!res.diagnostics.empty()) {
            runner.expect_eq_str(res.diagnostics[0].message,
                                 "jump target out of bounds",
                                 "jump bounds message", __LINE__);
        }
    }

    // Un-sema'd call arity mismatch should fail cleanly in BytecodeCompiler.
    const std::string_view bad_arity =
        "int f(int x) { return x; }\n"
        "int main() { return f(1, 2); }\n";
    const minicc::ParseResult bad_arity_parsed =
        parse_source(bad_arity, runner, __LINE__);
    if (bad_arity_parsed.ok()) {
        const minicc::BytecodeCompiler compiler(*bad_arity_parsed.program);
        const minicc::CompileResult compiled = compiler.compile();
        runner.expect(!compiled.ok(), "un-sema'd arity mismatch must fail",
                      __LINE__);
        runner.expect(
            has_diagnostic_containing(
                compiled.diagnostics,
                "function 'f' expects 1 argument(s), but got 2"),
            "compiler should report arity mismatch", __LINE__);
    }
}

void run_vm_suite(TestRunner& runner) {
    test_vm_disassembly_and_structure(runner);
    test_vm_differential_arithmetic_and_types(runner);
    test_vm_differential_control_flow_and_short_circuit(runner);
    test_vm_differential_scoping_slots_and_globals(runner);
    test_vm_differential_functions_and_recursion(runner);
    test_vm_differential_runtime_errors(runner);
    test_vm_review_edge_cases(runner);
}

void run_error_suite(TestRunner& runner) {
    test_lexical_errors(runner);
    test_syntactical_errors(runner);
}

}  // namespace

int main(int argc, char* argv[]) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    const std::string_view suite = (args.size() > 1) ? args[1] : "all";

    TestRunner runner;
    if (suite == "lexer") {
        run_lexer_suite(runner);
    } else if (suite == "parser") {
        run_parser_suite(runner);
    } else if (suite == "sema") {
        run_sema_suite(runner);
    } else if (suite == "interpreter") {
        run_interpreter_suite(runner);
    } else if (suite == "vm") {
        run_vm_suite(runner);
    } else if (suite == "errors") {
        run_error_suite(runner);
    } else if (suite == "all") {
        run_lexer_suite(runner);
        run_parser_suite(runner);
        run_sema_suite(runner);
        run_interpreter_suite(runner);
        run_vm_suite(runner);
        run_error_suite(runner);
    } else {
        std::cerr << "Unknown test suite: " << suite << '\n';
        return 1;
    }

    if (runner.failures() != 0) {
        std::cerr << runner.failures() << " assertion(s) failed.\n";
        return 1;
    }
    return 0;
}
