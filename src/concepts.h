#pragma once

#include <concepts>
#include <string_view>

namespace doppio {

template <class E>
concept Error = requires (const E& error) {
    { error.message() } -> std::convertible_to<std::string_view>;
};

} // namespace doppio
