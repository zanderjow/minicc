#ifndef MINICC_PARSER_H
#define MINICC_PARSER_H

#include <memory>
#include <span>
#include <vector>

#include "minicc/ast.h"
#include "minicc/diagnostic.h"
#include "minicc/token.h"

namespace minicc {

struct ParseResult {
    std::unique_ptr<Program> program;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept {
        return diagnostics.empty() && program != nullptr;
    }
};

class Parser {
public:
    explicit Parser(std::span<const Token> tokens) noexcept;

    [[nodiscard]] ParseResult parse() const;

private:
    std::span<const Token> tokens_;
};

}  // namespace minicc

#endif  // MINICC_PARSER_H
