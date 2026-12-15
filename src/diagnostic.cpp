#include "minicc/diagnostic.h"

#include <string>

namespace minicc {

namespace {

[[nodiscard]] std::string format_location(int line, int column) {
    std::string loc = "at line " + std::to_string(line);
    if (column > 0) {
        loc += ", col " + std::to_string(column);
    }
    return loc;
}

}  // namespace

std::string format_diagnostic(const Diagnostic& diagnostic) {
    if (diagnostic.kind == DiagnosticKind::Runtime && diagnostic.line <= 0) {
        return "Error type (Runtime): " + diagnostic.message + ".";
    }
    const std::string location =
        format_location(diagnostic.line, diagnostic.column);
    switch (diagnostic.kind) {
        case DiagnosticKind::Syntactical:
            return "Error type (Syntactical) " + location + ".";
        case DiagnosticKind::Semantic:
            return "Error type (Semantic) " + location + ": " +
                   diagnostic.message + ".";
        case DiagnosticKind::Lexical:
            return "Error type (Lexical) " + location + ": " +
                   diagnostic.message + ".";
        case DiagnosticKind::Runtime:
            return "Error type (Runtime) " + location + ": " +
                   diagnostic.message + ".";
    }
    return "Error type (Unknown) " + location + ".";
}

}  // namespace minicc
