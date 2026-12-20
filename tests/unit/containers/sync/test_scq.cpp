#include "containers/sync/scq.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <random>
#include <type_traits>
#include <utility>

namespace {

using doppio::containers::sync::SCQ;
using doppio::containers::sync::SCQError;

template <std::size_t Capacity>
concept ValidCapacity = requires { typename SCQ<int, Capacity>; };

static_assert(!ValidCapacity<0>);
static_assert(!ValidCapacity<3>);

template <class Capacity>
class SCQContract : public ::testing::Test {};

using Capacities = ::testing::Types<
    std::integral_constant<std::size_t, 1>,
    std::integral_constant<std::size_t, 2>,
    std::integral_constant<std::size_t, 8>,
    std::integral_constant<std::size_t, 64>>;
TYPED_TEST_SUITE(SCQContract, Capacities);

TYPED_TEST(SCQContract, EmptyBeforeAndAfterUse) {
    SCQ<int, TypeParam::value> queue;
    const auto empty = queue.Pop();
    ASSERT_FALSE(empty.has_value());
    EXPECT_EQ(empty.error(), SCQError::SCQIsEmpty);
    EXPECT_EQ(empty.error().message(), "SCQ is empty");

    for (int value = 0; value < 3; ++value) {
        ASSERT_TRUE(queue.Push(value).has_value());
        const auto result = queue.Pop();
        ASSERT_TRUE(result.has_value());
        EXPECT_EQ(*result, value);
        const auto drained = queue.Pop();
        ASSERT_FALSE(drained.has_value());
        EXPECT_EQ(drained.error(), SCQError::SCQIsEmpty);
    }
}

TYPED_TEST(SCQContract, FullQueueRejectsPushAndPreservesFifo) {
    constexpr auto capacity = TypeParam::value;
    SCQ<std::size_t, capacity> queue;
    for (std::size_t value = 0; value < capacity; ++value) {
        ASSERT_TRUE(queue.Push(value).has_value());
    }
    const auto full = queue.Push(capacity);
    ASSERT_FALSE(full.has_value());
    EXPECT_EQ(full.error(), SCQError::SCQIsFull);
    EXPECT_EQ(full.error().message(), "SCQ is full");

    for (std::size_t value = 0; value < capacity; ++value) {
        const auto result = queue.Pop();
        ASSERT_TRUE(result.has_value());
        EXPECT_EQ(*result, value);
    }
    EXPECT_FALSE(queue.Pop().has_value());
    ASSERT_TRUE(queue.Push(capacity).has_value());
    const auto reused = queue.Pop();
    ASSERT_TRUE(reused.has_value());
    EXPECT_EQ(*reused, capacity);
}

TYPED_TEST(SCQContract, MixedOperationsMatchReferenceQueue) {
    SCQ<int, TypeParam::value> queue;
    std::deque<int> expected;
    std::mt19937 random(0);
    constexpr int operations = 4096;
    for (int operation = 0; operation < operations; ++operation) {
        SCOPED_TRACE(operation);
        if (random() % 2 == 0) {
            const auto result = queue.Push(operation);
            if (expected.size() == TypeParam::value) {
                ASSERT_FALSE(result.has_value());
                EXPECT_EQ(result.error(), SCQError::SCQIsFull);
            } else {
                ASSERT_TRUE(result.has_value());
                expected.push_back(operation);
            }
        } else {
            const auto result = queue.Pop();
            if (expected.empty()) {
                ASSERT_FALSE(result.has_value());
                EXPECT_EQ(result.error(), SCQError::SCQIsEmpty);
            } else {
                ASSERT_TRUE(result.has_value());
                EXPECT_EQ(*result, expected.front());
                expected.pop_front();
            }
        }
    }
    for (const auto value : expected) {
        const auto result = queue.Pop();
        ASSERT_TRUE(result.has_value());
        EXPECT_EQ(*result, value);
    }
    EXPECT_FALSE(queue.Pop().has_value());
}

struct Lifetime {
    int live = 0;
    int constructed = 0;
    int destroyed = 0;
    int copies = 0;
    int moves = 0;
};

// Track every object's lifetime, including moved-from objects left in a queue slot.
struct Tracked {
    Lifetime& lifetime;
    int value;

    Tracked(Lifetime& lifetime_, int value_) noexcept
        : lifetime(lifetime_)
        , value(value_) {
        ++lifetime.live;
        ++lifetime.constructed;
    }

    Tracked(const Tracked& other) noexcept
        : Tracked(other.lifetime, other.value) {
        ++lifetime.copies;
    }

    Tracked(Tracked&& other) noexcept
        : Tracked(other.lifetime, std::exchange(other.value, -1)) {
        ++lifetime.moves;
    }

    ~Tracked() {
        --lifetime.live;
        ++lifetime.destroyed;
    }
};

TEST(SCQ, CopiesLvaluesAndMovesRvalues) {
    Lifetime lifetime;
    {
        SCQ<Tracked, 4> queue;
        Tracked mutable_source(lifetime, 11);
        const Tracked const_source(lifetime, 22);
        Tracked moved_source(lifetime, 33);
        ASSERT_TRUE(queue.Push(mutable_source).has_value());
        ASSERT_TRUE(queue.Push(const_source).has_value());
        ASSERT_TRUE(queue.Push(std::move(moved_source)).has_value());
        EXPECT_EQ(mutable_source.value, 11);
        EXPECT_EQ(const_source.value, 22);
        EXPECT_EQ(moved_source.value, -1);
        EXPECT_EQ(lifetime.copies, 2);
        EXPECT_EQ(lifetime.moves, 1);
        for (const auto value : {11, 22, 33}) {
            const auto result = queue.Pop();
            ASSERT_TRUE(result.has_value());
            EXPECT_EQ(result->value, value);
        }
        EXPECT_EQ(lifetime.live, 3);
    }
    EXPECT_EQ(lifetime.live, 0);
    EXPECT_EQ(lifetime.constructed, lifetime.destroyed);
}

TEST(SCQ, RejectedPushDoesNotMoveFromArgument) {
    Lifetime lifetime;
    {
        SCQ<Tracked, 2> queue;
        ASSERT_TRUE(queue.Push(Tracked(lifetime, 1)).has_value());
        ASSERT_TRUE(queue.Push(Tracked(lifetime, 2)).has_value());
        Tracked rejected(lifetime, 3);
        const auto moves = lifetime.moves;
        const auto result = queue.Push(std::move(rejected));
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), SCQError::SCQIsFull);
        EXPECT_EQ(rejected.value, 3);
        EXPECT_EQ(lifetime.moves, moves);
    }
    EXPECT_EQ(lifetime.live, 0);
    EXPECT_EQ(lifetime.constructed, lifetime.destroyed);
}

TEST(SCQ, DestroysPoppedObjectsBeforeReusingSlots) {
    Lifetime lifetime;
    {
        SCQ<Tracked, 2> queue;
        EXPECT_EQ(lifetime.live, 0);
        for (int value = 0; value < 32; ++value) {
            ASSERT_TRUE(queue.Push(Tracked(lifetime, value)).has_value());
            EXPECT_EQ(lifetime.live, 1);
            {
                const auto result = queue.Pop();
                ASSERT_TRUE(result.has_value());
                EXPECT_EQ(result->value, value);
                EXPECT_EQ(lifetime.live, 1);
            }
            EXPECT_EQ(lifetime.live, 0);
        }
    }
    EXPECT_EQ(lifetime.constructed, lifetime.destroyed);
}

TEST(SCQ, DestroysRemainingObjects) {
    Lifetime lifetime;
    {
        SCQ<Tracked, 4> queue;
        for (int value = 0; value < 3; ++value) {
            ASSERT_TRUE(queue.Push(Tracked(lifetime, value)).has_value());
        }
        {
            const auto result = queue.Pop();
            ASSERT_TRUE(result.has_value());
            EXPECT_EQ(result->value, 0);
        }
        EXPECT_EQ(lifetime.live, 2);
    }
    EXPECT_EQ(lifetime.live, 0);
    EXPECT_EQ(lifetime.constructed, lifetime.destroyed);
}

struct alignas(128) AlignedPayload {
    std::array<std::uint64_t, 16> words;
};

TEST(SCQ, SupportsOverAlignedPayloads) {
    SCQ<AlignedPayload, 4> queue;
    static_assert(alignof(decltype(queue)) >= alignof(AlignedPayload));
    for (std::uint64_t value = 0; value < 16; ++value) {
        AlignedPayload payload;
        payload.words.fill(value);
        ASSERT_TRUE(queue.Push(payload).has_value());
        const auto result = queue.Pop();
        ASSERT_TRUE(result.has_value());
        EXPECT_EQ(result->words, payload.words);
    }
}

struct ReverseMapper {
    std::size_t map(std::size_t index) const noexcept { return 3 - index; }
};

TEST(SCQ, CustomMapperPreservesFifo) {
    SCQ<int, 4, ReverseMapper> queue;
    for (int value = 0; value < 4; ++value) {
        ASSERT_TRUE(queue.Push(value).has_value());
    }
    for (int value = 0; value < 4; ++value) {
        const auto result = queue.Pop();
        ASSERT_TRUE(result.has_value());
        EXPECT_EQ(*result, value);
    }
}

TEST(SCQ, ReusesSlotsAcrossNarrowCounterWraparound) {
    using IndexQueue = doppio::containers::sync::CasIndexRingBuffer<8, std::uint8_t>;
    SCQ<int, 8, doppio::IdentIndexMapper<std::size_t>, IndexQueue> queue;
    for (int round = 0; round < 64; ++round) {
        SCOPED_TRACE(round);
        for (int offset = 0; offset < 8; ++offset) {
            ASSERT_TRUE(queue.Push(round * 8 + offset).has_value());
        }
        for (int offset = 0; offset < 8; ++offset) {
            const auto result = queue.Pop();
            ASSERT_TRUE(result.has_value());
            EXPECT_EQ(*result, round * 8 + offset);
        }
        EXPECT_FALSE(queue.Pop().has_value());
    }
}

} // namespace
