#pragma once

#include <bit>
#include <cstddef>

namespace doppio {

template <class I = std::size_t>
struct IdentIndexMapper {
    I map(const I& index) const { return index; }
};

template <std::size_t S, std::size_t B, std::size_t Stride = 8>
    requires (
        S > 0 && (S & (S - 1)) == 0 && B > 0 && (B & (B - 1)) == 0 && B <= S && Stride > 0 && (Stride & (Stride - 1)) == 0 && Stride <= B
    )
struct BlockInterleavedMapper {
    [[nodiscard]] constexpr std::size_t map(std::size_t index) const noexcept {
        constexpr auto lanes = B / Stride;
        const auto block = index & ~(B - 1);
        const auto local = index & (B - 1);
        return block + ((local & (lanes - 1)) * Stride) + (local / lanes);
    }
};

template <std::size_t S, std::size_t B>
    requires (std::has_single_bit(S) && std::has_single_bit(B) && B <= S)
struct BitReversedMapper {
    [[nodiscard]] constexpr std::size_t map(std::size_t index) const noexcept {
        constexpr auto bits = std::countr_zero(B);

        const auto block = index & ~(B - 1);
        auto local = index & (B - 1);
        std::size_t reversed = 0;

        for (int i = 0; i < bits; ++i) {
            reversed = (reversed << 1) | (local & 1);
            local >>= 1;
        }

        return block | reversed;
    }
};

} // namespace doppio
