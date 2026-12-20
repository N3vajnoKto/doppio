#include "containers/sync/index_queue.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <random>
#include <ranges>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

using doppio::containers::sync::CasIndexRingBuffer;
using doppio::containers::sync::SCQIndexRingBuffer;

TEST(IndexQueue, CasReusesSlotAcrossCounterWraparound) {
    using Queue = CasIndexRingBuffer<8, std::uint8_t>;
    Queue queue;
    for (int i = 0; i < 512; ++i) {
        queue.Push(0);
        ASSERT_EQ(queue.Pop(), 0) << "iteration " << i;
    }
}

template <class Implementation, std::size_t Capacity>
struct QueueCase {
    using Queue = Implementation;
    static constexpr std::size_t capacity = Capacity;
};

template <class Queue>
using QueueIndex = std::remove_cv_t<decltype(Queue::npos)>;

template <class Queue>
void PushRange(Queue& q, std::size_t first, std::size_t count) {
    for (auto index : std::views::iota(first, first + count)) {
        q.Push(static_cast<QueueIndex<Queue>>(index));
    }
}

template <class Queue>
void ReadIndexes(Queue& q, std::size_t count, std::vector<std::size_t>& received) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (received.size() < count) {
        auto value = q.Pop();
        if (value == Queue::npos) {
            ASSERT_LT(std::chrono::steady_clock::now(), deadline) << "Received " << received.size() << " of " << count << " indices";
            std::this_thread::yield();
            continue;
        }
        received.push_back(static_cast<std::size_t>(value));
    }
}

template <std::size_t ProducerCount, std::size_t ConsumerCount, class Queue>
auto RunConcurrentRound(Queue& q, std::size_t reads_per_consumer, std::size_t writes_per_producer = 0, std::size_t first_index = 0) {
    std::barrier start(ProducerCount + ConsumerCount);
    std::array<std::vector<std::size_t>, ConsumerCount> results;
    std::vector<std::jthread> workers;
    workers.reserve(ProducerCount + ConsumerCount);
    for (auto& received : results) {
        received.reserve(reads_per_consumer);
    }
    for (auto& received : results) {
        workers.emplace_back([&q, &start, &received, reads_per_consumer] {
            start.arrive_and_wait();
            ReadIndexes(q, reads_per_consumer, received);
        });
    }

    for (auto producer : std::views::iota(std::size_t{0}, ProducerCount)) {
        auto begin = first_index + producer * writes_per_producer;
        workers.emplace_back([&q, &start, begin, writes_per_producer] {
            start.arrive_and_wait();
            PushRange(q, begin, writes_per_producer);
        });
    }

    for (auto& worker : workers) {
        worker.join();
    }
    return results;
}

template <std::size_t N, class Queue, std::size_t ConsumerCount>
void ExpectEachIndexOnce(Queue& q, const std::array<std::vector<std::size_t>, ConsumerCount>& results) {
    std::array<bool, N> seen{};
    std::size_t received = 0;
    for (const auto& per_consumer : results) {
        for (auto index : per_consumer) {
            ASSERT_LT(index, N);
            auto& was_seen = seen.at(index);
            ASSERT_FALSE(was_seen) << "Duplicate index " << index;
            was_seen = true;
            ++received;
        }
    }
    ASSERT_EQ(received, N);
    ASSERT_EQ(q.Pop(), Queue::npos);
}

template <class Case>
class IndexQueueContract : public ::testing::Test {};

TYPED_TEST_SUITE_P(IndexQueueContract);

TYPED_TEST_P(IndexQueueContract, EmptyBeforeAndAfterUse) {
    using Queue = TypeParam::Queue;
    Queue q;

    ASSERT_EQ(q.Pop(), Queue::npos);
    for (int attempt = 0; attempt < 2; ++attempt) {
        q.Push(0);
        ASSERT_EQ(q.Pop(), 0);
        ASSERT_EQ(q.Pop(), Queue::npos);
    }
}

TYPED_TEST_P(IndexQueueContract, FullQueueDrainsInFifoOrder) {
    using Queue = TypeParam::Queue;
    constexpr auto N = TypeParam::capacity;
    Queue q;

    for (auto offset : std::views::iota(std::size_t{0}, N)) {
        q.Push(static_cast<QueueIndex<Queue>>(N - 1 - offset));
    }
    for (auto offset : std::views::iota(std::size_t{0}, N)) {
        ASSERT_EQ(q.Pop(), N - 1 - offset);
    }
    ASSERT_EQ(q.Pop(), Queue::npos);
}

TYPED_TEST_P(IndexQueueContract, MixedOperationsMatchFifo) {
    using Queue = TypeParam::Queue;
    using Index = QueueIndex<Queue>;
    constexpr auto N = TypeParam::capacity;
    constexpr int operations = 4096;
    Queue q;
    std::deque<Index> expected;
    std::mt19937 random(0);
    std::size_t next_index = 0;

    // Indices rotate in FIFO order, so an index is only reused after it has been popped.
    for (int operation = 0; operation < operations; ++operation) {
        SCOPED_TRACE(operation);
        if (expected.size() < N && (random() % 2 == 0)) {
            const auto index = static_cast<Index>(next_index % N);
            q.Push(index);
            expected.push_back(index);
            ++next_index;
            continue;
        }
        if (expected.empty()) {
            ASSERT_EQ(q.Pop(), Queue::npos);
            continue;
        }
        ASSERT_EQ(q.Pop(), expected.front());
        expected.pop_front();
    }

    for (auto index : expected) {
        ASSERT_EQ(q.Pop(), index);
    }
    ASSERT_EQ(q.Pop(), Queue::npos);
}

TYPED_TEST_P(IndexQueueContract, SpscPreservesOrder) {
    using Queue = TypeParam::Queue;
    constexpr auto N = TypeParam::capacity;
    Queue q;

    const auto results = RunConcurrentRound<1, 1>(q, N, N);
    const auto expected = std::views::iota(std::size_t{0}, N);
    ASSERT_TRUE(std::ranges::equal(results.front(), expected));
    ASSERT_EQ(q.Pop(), Queue::npos);
}

TYPED_TEST_P(IndexQueueContract, MpscPreservesProducerOrder) {
    using Queue = TypeParam::Queue;
    constexpr auto N = TypeParam::capacity;
    constexpr std::size_t producer_count = 4;
    static_assert(N % producer_count == 0);
    constexpr auto writes_per_producer = N / producer_count;
    Queue q;

    const auto results = RunConcurrentRound<producer_count, 1>(q, N, writes_per_producer);
    ASSERT_NO_FATAL_FAILURE(ExpectEachIndexOnce<N>(q, results));

    std::array<std::size_t, producer_count> next_offset{};
    for (auto index : results.front()) {
        auto producer = index / writes_per_producer;
        auto& expected = next_offset.at(producer);
        ASSERT_EQ(index % writes_per_producer, expected) << "Producer " << producer;
        ++expected;
    }
}

TYPED_TEST_P(IndexQueueContract, SpmcDeliversEachIndexOnce) {
    using Queue = TypeParam::Queue;
    constexpr auto N = TypeParam::capacity;
    constexpr std::size_t consumer_count = 4;
    static_assert(N % consumer_count == 0);
    Queue q;
    PushRange(q, 0, N);

    const auto results = RunConcurrentRound<0, consumer_count>(q, N / consumer_count);
    ASSERT_NO_FATAL_FAILURE(ExpectEachIndexOnce<N>(q, results));
    for (const auto& received : results) {
        ASSERT_TRUE(std::ranges::is_sorted(received));
    }
}

TYPED_TEST_P(IndexQueueContract, MpmcDeliversEachIndexOnceAcrossWraparound) {
    using Queue = TypeParam::Queue;
    constexpr auto N = TypeParam::capacity;
    constexpr std::size_t worker_count = 4;
    constexpr int rounds = 8;
    static_assert(N % worker_count == 0);
    Queue q;

    // Start the concurrent workload just before an 8-bit counter rolls over.
    constexpr int warmup = std::numeric_limits<std::uint8_t>::max();
    for (int step = 0; step < warmup; ++step) {
        q.Push(0);
        ASSERT_EQ(q.Pop(), 0) << "Warmup step " << step;
    }

    for (int round = 0; round < rounds; ++round) {
        SCOPED_TRACE(round);
        const auto results = RunConcurrentRound<worker_count, worker_count>(q, N / worker_count, N / worker_count);
        ASSERT_NO_FATAL_FAILURE(ExpectEachIndexOnce<N>(q, results));
    }
}

TYPED_TEST_P(IndexQueueContract, MpmcReadsOlderEntriesFirst) {
    using Queue = TypeParam::Queue;
    using Index = QueueIndex<Queue>;
    static_assert(TypeParam::capacity >= 4);
    constexpr int rounds = 8;
    Queue q;

    for (int round = 0; round < rounds; ++round) {
        SCOPED_TRACE(round);
        PushRange(q, 0, 2);
        const auto results = RunConcurrentRound<2, 2>(q, 1, 1, 2);
        ASSERT_EQ(results.front().size(), 1U);
        ASSERT_EQ(results.back().size(), 1U);
        std::array first{results.front().front(), results.back().front()};
        std::ranges::sort(first);
        EXPECT_EQ(first, (std::array<std::size_t, 2>{0, 1}));

        std::array last{q.Pop(), q.Pop()};
        std::ranges::sort(last);
        EXPECT_EQ(last, (std::array<Index, 2>{2, 3}));
        ASSERT_EQ(q.Pop(), Queue::npos);
    }
}

REGISTER_TYPED_TEST_SUITE_P(
    IndexQueueContract,
    EmptyBeforeAndAfterUse,
    FullQueueDrainsInFifoOrder,
    MixedOperationsMatchFifo,
    SpscPreservesOrder,
    MpscPreservesProducerOrder,
    SpmcDeliversEachIndexOnce,
    MpmcDeliversEachIndexOnceAcrossWraparound,
    MpmcReadsOlderEntriesFirst
);

using CasSmall = QueueCase<CasIndexRingBuffer<4>, 4>;
using CasLarge = QueueCase<CasIndexRingBuffer<1024>, 1024>;
using CasNarrow = QueueCase<CasIndexRingBuffer<8, std::uint8_t>, 8>;
using CasBlocked = QueueCase<CasIndexRingBuffer<256, std::size_t, doppio::BlockInterleavedMapper<256, 64>>, 256>;

INSTANTIATE_TYPED_TEST_SUITE_P(CasSmall, IndexQueueContract, CasSmall);
INSTANTIATE_TYPED_TEST_SUITE_P(CasLarge, IndexQueueContract, CasLarge);
INSTANTIATE_TYPED_TEST_SUITE_P(CasNarrow, IndexQueueContract, CasNarrow);
INSTANTIATE_TYPED_TEST_SUITE_P(CasBlocked, IndexQueueContract, CasBlocked);

using ScqSmall = QueueCase<SCQIndexRingBuffer<4>, 4>;
using ScqLarge = QueueCase<SCQIndexRingBuffer<1024>, 1024>;
using ScqNarrow = QueueCase<SCQIndexRingBuffer<8, std::uint8_t>, 8>;
using ScqBlocked = QueueCase<SCQIndexRingBuffer<256, std::size_t, doppio::BlockInterleavedMapper<512, 64>>, 256>;

INSTANTIATE_TYPED_TEST_SUITE_P(ScqSmall, IndexQueueContract, ScqSmall);
INSTANTIATE_TYPED_TEST_SUITE_P(ScqLarge, IndexQueueContract, ScqLarge);
INSTANTIATE_TYPED_TEST_SUITE_P(ScqNarrow, IndexQueueContract, ScqNarrow);
INSTANTIATE_TYPED_TEST_SUITE_P(ScqBlocked, IndexQueueContract, ScqBlocked);

} // namespace
