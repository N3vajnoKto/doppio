#pragma once

#include <type_traits>

namespace doppio {

template <class I>
    requires (std::is_integral_v<I>)
int ModularCompare(I a, I b) {
    return ((a > b) - (a < b)) * ((a - b) > sizeof(I) * 4);
}

} // namespace doppio
