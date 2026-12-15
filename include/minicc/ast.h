#ifndef MINICC_AST_H
#define MINICC_AST_H

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace minicc {

struct Expr;
struct Stmt;

using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;

enum class UnaryOp : std::uint8_t {
    Negate,
    LogicalNot,
    PreIncrement,
    PreDecrement,
    PostIncrement,
    PostDecrement,
};

enum class BinaryOp : std::uint8_t {
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    LogicalAnd,
    LogicalOr,
};

enum class AssignOp : std::uint8_t {
    Assign,
    AddAssign,
    SubAssign,
    MulAssign,
    DivAssign,
    ModAssign,
};

struct LiteralExpr {
    std::variant<std::int64_t, double, bool, std::string> value;
    std::string raw_lexeme;
};

struct VarExpr {
    std::string name;
};

struct UnaryExpr {
    UnaryOp op{UnaryOp::Negate};
    ExprPtr operand;
};

struct BinaryExpr {
    BinaryOp op{BinaryOp::Add};
    ExprPtr lhs;
    ExprPtr rhs;
};

struct AssignExpr {
    AssignOp op{AssignOp::Assign};
    ExprPtr target;
    ExprPtr value;
};

struct CallExpr {
    std::string callee;
    std::vector<ExprPtr> arguments;
};

struct Expr {
    using Variant = std::variant<LiteralExpr, VarExpr, UnaryExpr, BinaryExpr,
                                 AssignExpr, CallExpr>;

    int line{0};
    int column{0};
    Variant node;
};

struct ParamDecl {
    std::string type_name;
    std::string name;
    int line{0};
    int column{0};
};

struct VarDecl {
    std::string type_name;
    std::string name;
    ExprPtr initializer;
    int line{0};
    int column{0};
};

struct BlockStmt {
    std::vector<StmtPtr> statements;
};

struct IfStmt {
    ExprPtr condition;
    StmtPtr then_branch;
    StmtPtr else_branch;
};

struct WhileStmt {
    ExprPtr condition;
    StmtPtr body;
};

struct ForStmt {
    std::vector<StmtPtr> init;
    ExprPtr condition;
    ExprPtr step;
    StmtPtr body;
};

struct BreakStmt {};

struct ContinueStmt {};

struct ReturnStmt {
    ExprPtr value;
};

struct ExprStmt {
    ExprPtr expression;
};

struct Stmt {
    using Variant =
        std::variant<BlockStmt, IfStmt, WhileStmt, ForStmt, BreakStmt,
                     ContinueStmt, ReturnStmt, ExprStmt, VarDecl>;

    int line{0};
    int column{0};
    Variant node;
};

struct FunctionDecl {
    std::string return_type;
    std::string name;
    std::vector<ParamDecl> params;
    StmtPtr body;
    int line{0};
    int column{0};
};

using TopLevelDecl = std::variant<FunctionDecl, VarDecl>;

struct Program {
    std::vector<TopLevelDecl> declarations;
};

[[nodiscard]] ExprPtr make_expr(int line, int column, Expr::Variant node);
[[nodiscard]] StmtPtr make_stmt(int line, int column, Stmt::Variant node);

[[nodiscard]] std::string_view unary_op_symbol(UnaryOp op) noexcept;
[[nodiscard]] std::string_view binary_op_symbol(BinaryOp op) noexcept;
[[nodiscard]] std::string_view assign_op_symbol(AssignOp op) noexcept;
[[nodiscard]] std::string format_ast(const Program& program);

}  // namespace minicc

#endif  // MINICC_AST_H
