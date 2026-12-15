#include "minicc/ast.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "minicc/detail/utils.h"

namespace minicc {

namespace {

void append_indent(std::string& out, std::size_t depth) {
    out.append(depth * 2, ' ');
}

void append_line_suffix(std::string& out, int line) {
    out.append(" (line ");
    out.append(std::to_string(line));
    out.append(")\n");
}

void format_expr(const Expr& expr, std::size_t depth, std::string& out);
void format_stmt(const Stmt& stmt, std::size_t depth, std::string& out);

void format_var_decl(const VarDecl& decl, std::size_t depth, std::string& out) {
    append_indent(out, depth);
    out.append("VarDecl ");
    out.append(decl.type_name);
    out.push_back(' ');
    out.append(decl.name);
    append_line_suffix(out, decl.line);
    if (decl.initializer != nullptr) {
        format_expr(*decl.initializer, depth + 1, out);
    }
}

void format_expr(const Expr& expr, std::size_t depth, std::string& out) {
    const int line = expr.line;
    std::visit(
        detail::Overloaded{
            [&](const LiteralExpr& lit) {
                append_indent(out, depth);
                out.append("LiteralExpr ");
                if (const auto* int_val = std::get_if<std::int64_t>(&lit.value);
                    int_val != nullptr) {
                    out.append(std::to_string(*int_val));
                } else if (const auto* bool_val = std::get_if<bool>(&lit.value);
                           bool_val != nullptr) {
                    out.append(*bool_val ? "true" : "false");
                } else {
                    out.append(lit.raw_lexeme);
                }
                append_line_suffix(out, line);
            },
            [&](const VarExpr& var) {
                append_indent(out, depth);
                out.append("VarExpr ");
                out.append(var.name);
                append_line_suffix(out, line);
            },
            [&](const UnaryExpr& unary) {
                append_indent(out, depth);
                out.append("UnaryExpr ");
                out.append(unary_op_symbol(unary.op));
                append_line_suffix(out, line);
                if (unary.operand != nullptr) {
                    format_expr(*unary.operand, depth + 1, out);
                }
            },
            [&](const BinaryExpr& binary) {
                append_indent(out, depth);
                out.append("BinaryExpr ");
                out.append(binary_op_symbol(binary.op));
                append_line_suffix(out, line);
                if (binary.lhs != nullptr) {
                    format_expr(*binary.lhs, depth + 1, out);
                }
                if (binary.rhs != nullptr) {
                    format_expr(*binary.rhs, depth + 1, out);
                }
            },
            [&](const AssignExpr& assign) {
                append_indent(out, depth);
                out.append("AssignExpr");
                if (assign.op != AssignOp::Assign) {
                    out.push_back(' ');
                    out.append(assign_op_symbol(assign.op));
                }
                append_line_suffix(out, line);
                if (assign.target != nullptr) {
                    format_expr(*assign.target, depth + 1, out);
                }
                if (assign.value != nullptr) {
                    format_expr(*assign.value, depth + 1, out);
                }
            },
            [&](const CallExpr& call) {
                append_indent(out, depth);
                out.append("CallExpr ");
                out.append(call.callee);
                append_line_suffix(out, line);
                for (const auto& arg : call.arguments) {
                    if (arg != nullptr) {
                        format_expr(*arg, depth + 1, out);
                    }
                }
            },
        },
        expr.node);
}

void format_stmt(const Stmt& stmt, std::size_t depth, std::string& out) {
    const int line = stmt.line;
    std::visit(
        detail::Overloaded{
            [&](const BlockStmt& block) {
                append_indent(out, depth);
                out.append("BlockStmt");
                append_line_suffix(out, line);
                for (const auto& child : block.statements) {
                    if (child != nullptr) {
                        format_stmt(*child, depth + 1, out);
                    }
                }
            },
            [&](const IfStmt& if_stmt) {
                append_indent(out, depth);
                out.append("IfStmt");
                append_line_suffix(out, line);
                if (if_stmt.condition != nullptr) {
                    append_indent(out, depth + 1);
                    out.append("Condition\n");
                    format_expr(*if_stmt.condition, depth + 2, out);
                }
                if (if_stmt.then_branch != nullptr) {
                    append_indent(out, depth + 1);
                    out.append("Then\n");
                    format_stmt(*if_stmt.then_branch, depth + 2, out);
                }
                if (if_stmt.else_branch != nullptr) {
                    append_indent(out, depth + 1);
                    out.append("Else\n");
                    format_stmt(*if_stmt.else_branch, depth + 2, out);
                }
            },
            [&](const WhileStmt& while_stmt) {
                append_indent(out, depth);
                out.append("WhileStmt");
                append_line_suffix(out, line);
                if (while_stmt.condition != nullptr) {
                    append_indent(out, depth + 1);
                    out.append("Condition\n");
                    format_expr(*while_stmt.condition, depth + 2, out);
                }
                if (while_stmt.body != nullptr) {
                    append_indent(out, depth + 1);
                    out.append("Body\n");
                    format_stmt(*while_stmt.body, depth + 2, out);
                }
            },
            [&](const ForStmt& for_stmt) {
                append_indent(out, depth);
                out.append("ForStmt");
                append_line_suffix(out, line);
                if (!for_stmt.init.empty()) {
                    append_indent(out, depth + 1);
                    out.append("Init\n");
                    for (const auto& init_stmt : for_stmt.init) {
                        if (init_stmt != nullptr) {
                            format_stmt(*init_stmt, depth + 2, out);
                        }
                    }
                }
                if (for_stmt.condition != nullptr) {
                    append_indent(out, depth + 1);
                    out.append("Condition\n");
                    format_expr(*for_stmt.condition, depth + 2, out);
                }
                if (for_stmt.step != nullptr) {
                    append_indent(out, depth + 1);
                    out.append("Step\n");
                    format_expr(*for_stmt.step, depth + 2, out);
                }
                if (for_stmt.body != nullptr) {
                    append_indent(out, depth + 1);
                    out.append("Body\n");
                    format_stmt(*for_stmt.body, depth + 2, out);
                }
            },
            [&](const BreakStmt&) {
                append_indent(out, depth);
                out.append("BreakStmt");
                append_line_suffix(out, line);
            },
            [&](const ContinueStmt&) {
                append_indent(out, depth);
                out.append("ContinueStmt");
                append_line_suffix(out, line);
            },
            [&](const ReturnStmt& ret) {
                append_indent(out, depth);
                out.append("ReturnStmt");
                append_line_suffix(out, line);
                if (ret.value != nullptr) {
                    format_expr(*ret.value, depth + 1, out);
                }
            },
            [&](const ExprStmt& expr_stmt) {
                append_indent(out, depth);
                out.append("ExprStmt");
                append_line_suffix(out, line);
                if (expr_stmt.expression != nullptr) {
                    format_expr(*expr_stmt.expression, depth + 1, out);
                }
            },
            [&](const VarDecl& var_decl) {
                format_var_decl(var_decl, depth, out);
            },
        },
        stmt.node);
}

void format_function_decl(const FunctionDecl& fn, std::size_t depth,
                          std::string& out) {
    append_indent(out, depth);
    out.append("FunctionDecl ");
    out.append(fn.return_type);
    out.push_back(' ');
    out.append(fn.name);
    out.push_back('(');
    for (std::size_t idx = 0; idx < fn.params.size(); ++idx) {
        if (idx > 0) {
            out.append(", ");
        }
        out.append(fn.params[idx].type_name);
        out.push_back(' ');
        out.append(fn.params[idx].name);
    }
    out.push_back(')');
    append_line_suffix(out, fn.line);
    if (fn.body != nullptr) {
        format_stmt(*fn.body, depth + 1, out);
    }
}

}  // namespace

ExprPtr make_expr(int line, int column, Expr::Variant node) {
    return std::make_unique<Expr>(
        Expr{.line = line, .column = column, .node = std::move(node)});
}

StmtPtr make_stmt(int line, int column, Stmt::Variant node) {
    return std::make_unique<Stmt>(
        Stmt{.line = line, .column = column, .node = std::move(node)});
}

std::string_view unary_op_symbol(UnaryOp op) noexcept {
    switch (op) {
        case UnaryOp::Negate:
            return "-";
        case UnaryOp::LogicalNot:
            return "!";
        case UnaryOp::PreIncrement:
            return "pre++";
        case UnaryOp::PreDecrement:
            return "pre--";
        case UnaryOp::PostIncrement:
            return "post++";
        case UnaryOp::PostDecrement:
            return "post--";
    }
    return "?";
}

std::string_view binary_op_symbol(BinaryOp op) noexcept {
    switch (op) {
        case BinaryOp::Add:
            return "+";
        case BinaryOp::Sub:
            return "-";
        case BinaryOp::Mul:
            return "*";
        case BinaryOp::Div:
            return "/";
        case BinaryOp::Mod:
            return "%";
        case BinaryOp::Equal:
            return "==";
        case BinaryOp::NotEqual:
            return "!=";
        case BinaryOp::Less:
            return "<";
        case BinaryOp::LessEqual:
            return "<=";
        case BinaryOp::Greater:
            return ">";
        case BinaryOp::GreaterEqual:
            return ">=";
        case BinaryOp::LogicalAnd:
            return "&&";
        case BinaryOp::LogicalOr:
            return "||";
    }
    return "?";
}

std::string_view assign_op_symbol(AssignOp op) noexcept {
    switch (op) {
        case AssignOp::Assign:
            return "=";
        case AssignOp::AddAssign:
            return "+=";
        case AssignOp::SubAssign:
            return "-=";
        case AssignOp::MulAssign:
            return "*=";
        case AssignOp::DivAssign:
            return "/=";
        case AssignOp::ModAssign:
            return "%=";
    }
    return "?";
}

std::string format_ast(const Program& program) {
    std::string out = "Program\n";
    for (const auto& decl : program.declarations) {
        std::visit(
            detail::Overloaded{
                [&](const FunctionDecl& fn) {
                    format_function_decl(fn, 1, out);
                },
                [&](const VarDecl& var) { format_var_decl(var, 1, out); },
            },
            decl);
    }
    return out;
}

}  // namespace minicc
