#ifndef MINICC_DETAIL_UTILS_H
#define MINICC_DETAIL_UTILS_H

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

namespace minicc::detail {

template <typename... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};

template <typename... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

struct TransparentStringHash {
    using is_transparent = void;

    [[nodiscard]] std::size_t operator()(
        std::string_view value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }

    [[nodiscard]] std::size_t operator()(
        const std::string& value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }
};

}  // namespace minicc::detail

#endif  // MINICC_DETAIL_UTILS_H
