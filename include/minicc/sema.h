#ifndef MINICC_SEMA_H
#define MINICC_SEMA_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "minicc/ast.h"
#include "minicc/detail/utils.h"
#include "minicc/diagnostic.h"

namespace minicc {

enum class TypeKind : std::uint8_t {
    Int,
    Float,
    Bool,
    Void,
    String,
    Error,
};

enum class SymbolKind : std::uint8_t {
    Variable,
    Function,
};

struct Symbol {
    SymbolKind kind{SymbolKind::Variable};
    std::string name;
    TypeKind type{TypeKind::Error};
    std::vector<TypeKind> param_types;
    int line{0};
    int column{0};
    bool is_builtin{false};
};

class SymbolTable {
public:
    SymbolTable();

    void enter_scope();
    void exit_scope() noexcept;

    [[nodiscard]] bool declare(const Symbol& symbol);
    [[nodiscard]] const Symbol* lookup(std::string_view name) const noexcept;
    [[nodiscard]] const Symbol* lookup_current_scope(
        std::string_view name) const noexcept;
    [[nodiscard]] std::size_t depth() const noexcept;

private:
    using ScopeMap =
        std::unordered_map<std::string, Symbol, detail::TransparentStringHash,
                           std::equal_to<>>;

    std::vector<ScopeMap> scopes_;
};

struct SemaResult {
    std::vector<Diagnostic> diagnostics;
    std::unordered_map<const Expr*, TypeKind> expr_types;

    [[nodiscard]] bool ok() const noexcept { return diagnostics.empty(); }
    [[nodiscard]] std::optional<TypeKind> type_of(
        const Expr* expr) const noexcept;
};

class SemanticAnalyzer {
public:
    explicit SemanticAnalyzer(const Program& program) noexcept;

    [[nodiscard]] SemaResult analyze() const;

private:
    const Program* program_{nullptr};
};

[[nodiscard]] std::string_view type_name(TypeKind type) noexcept;
[[nodiscard]] std::optional<TypeKind> parse_type_name(
    std::string_view name) noexcept;

}  // namespace minicc

#endif  // MINICC_SEMA_H
