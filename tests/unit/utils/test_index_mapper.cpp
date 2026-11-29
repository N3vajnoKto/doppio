#include "utils/index_mapper.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>

namespace {

template <std::size_t Size, std::size_t Block, std::size_t Stride>
void checkPermutation() {
    doppio::BlockInterleavedMapper<Size, Block, Stride> mapper;
    std::array<bool, Size> seen{};
    for (std::size_t index = 0; index < Size; ++index) {
        const auto mapped = mapper.map(index);
        ASSERT_LT(mapped, Size);
        ASSERT_FALSE(seen.at(mapped)) << "Collision at logical index " << index;
        seen.at(mapped) = true;
        EXPECT_EQ(mapped / Block, index / Block);
    }
}

TEST(BlockInterleavedMapper, IsPermutationWithinEachBlock) {
    checkPermutation<1, 1, 1>();
    checkPermutation<64, 64, 8>();
    checkPermutation<4096, 64, 8>();
    checkPermutation<4096, 256, 8>();
    checkPermutation<4096, 256, 16>();
    checkPermutation<4096, 256, 2>();
    checkPermutation<4096, 4096, 8>();
    checkPermutation<64, 8, 1>();
    checkPermutation<64, 8, 8>();
}

TEST(BlockInterleavedMapper, SpreadsAdjacentIndicesAndAdvancesToNextBlock) {
    constexpr doppio::BlockInterleavedMapper<256, 64> mapper;
    static_assert(mapper.map(0) == 0);
    static_assert(mapper.map(1) == 8);
    static_assert(mapper.map(7) == 56);
    static_assert(mapper.map(8) == 1);
    static_assert(mapper.map(63) == 63);
    static_assert(mapper.map(64) == 64);
    static_assert(mapper.map(65) == 72);
    for (std::size_t index = 1; index < 256; ++index) {
        if (index % 64 == 0)
            continue;
        const auto a = mapper.map(index - 1);
        const auto b = mapper.map(index);
        EXPECT_GE(a > b ? a - b : b - a, 8);
    }
}

template <std::size_t Size, std::size_t Block, std::size_t Stride>
concept ValidMapper = requires { typename doppio::BlockInterleavedMapper<Size, Block, Stride>; };

static_assert(!ValidMapper<0, 64, 8>);
static_assert(!ValidMapper<63, 32, 8>);
static_assert(!ValidMapper<64, 128, 8>);
static_assert(!ValidMapper<64, 0, 8>);
static_assert(!ValidMapper<64, 24, 8>);
static_assert(!ValidMapper<64, 64, 0>);
static_assert(!ValidMapper<64, 64, 3>);
static_assert(!ValidMapper<64, 64, 128>);

} // namespace
