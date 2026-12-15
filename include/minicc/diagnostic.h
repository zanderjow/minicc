#ifndef MINICC_DIAGNOSTIC_H
#define MINICC_DIAGNOSTIC_H

#include <cstdint>
#include <string>

namespace minicc {

enum class DiagnosticKind : std::uint8_t {
    Lexical,
    Syntactical,
    Semantic,
    Runtime,
};

struct Diagnostic {
    DiagnosticKind kind{DiagnosticKind::Lexical};
    int line{0};
    int column{0};
    std::string message;
};

[[nodiscard]] std::string format_diagnostic(const Diagnostic& diagnostic);

}  // namespace minicc

#endif  // MINICC_DIAGNOSTIC_H
