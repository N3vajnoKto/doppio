#pragma once

#include <cstddef>
#include <type_traits>

namespace doppio {

template <class I>
    requires (std::is_integral_v<I>)
consteval I Log2(I size) {
    I st = 0;
    while (size > 1) {
        ++st;
        size >>= 1;
    }
    return st;
}

} // namespace doppio
