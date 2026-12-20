#include "containers/sync/scq.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstddef>
#include <functional>
#include <thread>
#include <vector>

namespace {

using doppio::containers::sync::SCQ;
using doppio::containers::sync::SCQError;

constexpr std::size_t CAPACITY = 8;
constexpr std::size_t WRITES_PER_PRODUCER = 2048;

struct Payload {
    std::size_t id;
    std::size_t checksum;
};

template <std::size_t ConsumerCount>
struct TrafficResult {
    std::array<std::vector<Payload>, ConsumerCount> received;
    bool timed_out = false;
    bool unexpected_error = false;
};

template <std::size_t ProducerCount, std::size_t ConsumerCount, class Queue>
TrafficResult<ConsumerCount> runTraffic(Queue& queue) {
    constexpr auto reads_per_consumer = ProducerCount * WRITES_PER_PRODUCER / ConsumerCount;
    static_assert(ProducerCount * WRITES_PER_PRODUCER % ConsumerCount == 0);
    TrafficResult<ConsumerCount> result;
    for (auto& received : result.received)
        received.reserve(reads_per_consumer);

    std::atomic<bool> stop = false;
    std::atomic<bool> timed_out = false;
    std::atomic<bool> unexpected_error = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    const auto should_stop = [&] {
        if (stop.load())
            return true;
        if (std::chrono::steady_clock::now() < deadline)
            return false;
        timed_out.store(true);
        stop.store(true);
        return true;
    };

    std::barrier start(static_cast<std::ptrdiff_t>(ProducerCount + ConsumerCount));
    std::vector<std::jthread> workers;
    workers.reserve(ProducerCount + ConsumerCount);

    for (auto& received : result.received) {
        workers.emplace_back([&queue, &start, &received, &should_stop, &stop, &unexpected_error] {
            start.arrive_and_wait();
            while (received.size() < reads_per_consumer && !should_stop()) {
                const auto entry = queue.Pop();
                if (entry) {
                    received.push_back(*entry);
                } else if (entry.error() != SCQError::SCQIsEmpty) {
                    unexpected_error.store(true);
                    stop.store(true);
                } else {
                    std::this_thread::yield();
                }
            }
        });
    }

    for (std::size_t producer = 0; producer < ProducerCount; ++producer) {
        workers.emplace_back([&queue, &start, &should_stop, &stop, &unexpected_error, producer] {
            start.arrive_and_wait();
            for (std::size_t offset = 0; offset < WRITES_PER_PRODUCER; ++offset) {
                const auto id = producer * WRITES_PER_PRODUCER + offset;
                while (!should_stop()) {
                    const auto pushed = queue.Push(Payload{id, ~id});
                    if (pushed)
                        break;
                    if (pushed.error() != SCQError::SCQIsFull) {
                        unexpected_error.store(true);
                        stop.store(true);
                        break;
                    }
                    std::this_thread::yield();
                }
                if (stop.load())
                    return;
            }
        });
    }

    for (auto& worker : workers)
        worker.join();
    result.timed_out = timed_out.load();
    result.unexpected_error = unexpected_error.load();
    return result;
}

template <std::size_t ProducerCount, std::size_t ConsumerCount, class Queue>
void expectEachOnce(Queue& queue, const TrafficResult<ConsumerCount>& result) {
    ASSERT_FALSE(result.timed_out) << "Concurrent traffic did not finish before the deadline";
    ASSERT_FALSE(result.unexpected_error) << "Push/Pop returned an unexpected error";
    constexpr auto total = ProducerCount * WRITES_PER_PRODUCER;
    std::array<bool, total> seen{};
    std::size_t count = 0;
    for (const auto& received : result.received) {
        for (const auto& entry : received) {
            ASSERT_LT(entry.id, total);
            EXPECT_EQ(entry.checksum, ~entry.id) << "Incomplete payload for " << entry.id;
            ASSERT_FALSE(seen.at(entry.id)) << "Duplicate payload " << entry.id;
            seen.at(entry.id) = true;
            ++count;
        }
    }
    ASSERT_EQ(count, total);
    const auto empty = queue.Pop();
    ASSERT_FALSE(empty.has_value());
    EXPECT_EQ(empty.error(), SCQError::SCQIsEmpty);
}

using CasQueue = SCQ<Payload, CAPACITY>;
using ScqQueue = SCQ<Payload, CAPACITY, doppio::IdentIndexMapper<std::size_t>, doppio::containers::sync::SCQIndexRingBuffer<CAPACITY>>;

template <class Queue>
class SCQConcurrency : public ::testing::Test {};

using QueueTypes = ::testing::Types<CasQueue, ScqQueue>;
TYPED_TEST_SUITE(SCQConcurrency, QueueTypes);

TYPED_TEST(SCQConcurrency, SpscPreservesFifoAcrossSlotReuse) {
    TypeParam queue;
    const auto result = runTraffic<1, 1>(queue);
    ASSERT_NO_FATAL_FAILURE(expectEachOnce<1>(queue, result));
    for (std::size_t id = 0; id < WRITES_PER_PRODUCER; ++id)
        EXPECT_EQ(result.received.front().at(id).id, id);
}

TYPED_TEST(SCQConcurrency, MpscPreservesEachProducerOrder) {
    constexpr std::size_t producer_count = 4;
    TypeParam queue;
    const auto result = runTraffic<producer_count, 1>(queue);
    ASSERT_NO_FATAL_FAILURE(expectEachOnce<producer_count>(queue, result));
    std::array<std::size_t, producer_count> next_offset{};
    for (const auto& entry : result.received.front()) {
        const auto producer = entry.id / WRITES_PER_PRODUCER;
        EXPECT_EQ(entry.id % WRITES_PER_PRODUCER, next_offset.at(producer)) << "Producer " << producer;
        ++next_offset.at(producer);
    }
}

TYPED_TEST(SCQConcurrency, SpmcDeliversEachPayloadOnce) {
    TypeParam queue;
    const auto result = runTraffic<1, 4>(queue);
    ASSERT_NO_FATAL_FAILURE(expectEachOnce<1>(queue, result));
    for (const auto& received : result.received)
        EXPECT_TRUE(std::ranges::is_sorted(received, std::ranges::less{}, &Payload::id));
}

TYPED_TEST(SCQConcurrency, MpmcDeliversEachPayloadOnceAcrossSlotReuse) {
    TypeParam queue;
    const auto result = runTraffic<4, 4>(queue);
    ASSERT_NO_FATAL_FAILURE(expectEachOnce<4>(queue, result));
}

} // namespace
