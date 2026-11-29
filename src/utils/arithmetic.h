#pragma once

#include <limits>
#include <type_traits>

namespace doppio {

template <class I>
    requires (std::is_integral_v<I> && std::is_unsigned_v<I> && !std::is_same_v<I, bool>)
constexpr int ModularCompare(I a, I b) noexcept {
    // Ordering is undefined when the two values are exactly half a range apart.
    constexpr I half_range = I(1) << (std::numeric_limits<I>::digits - 1);
    const I diff = static_cast<I>(a - b);

    if (diff == 0) {
        return 0;
    }
    return diff < half_range ? 1 : -1;
}

} // namespace doppio
