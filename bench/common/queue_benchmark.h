#pragma once

#include "bench/common/benchmark.h"

#include <atomic>
#include <barrier>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace doppio::bench {

using Clock = std::chrono::steady_clock;

struct QueueMeasurement {
    std::uint64_t messages = 0;
    double seconds = 0;
    std::uint64_t queue_bytes = 0;
    std::uint64_t rss_peak_bytes = 0;
    LatencySummary push;
    LatencySummary pop;
};

inline std::uint64_t residentPeakBytes() {
#if defined(__unix__) || defined(__APPLE__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        throw std::runtime_error("getrusage failed");
#if defined(__APPLE__)
    return static_cast<std::uint64_t>(usage.ru_maxrss);
#else
    return static_cast<std::uint64_t>(usage.ru_maxrss) * 1024;
#endif
#else
    return 0;
#endif
}

namespace detail {

// Keep counters belonging to different workers on separate cache lines.
struct alignas(64) QueueWorker {
    std::uint64_t completed = 0;
    std::uint64_t sum = 0;
    std::uint64_t xor_sum = 0;
    Clock::time_point finished;
    std::vector<std::uint64_t> success_ns;
};

struct QueuePass {
    double seconds = 0;
    std::vector<QueueWorker> producers;
    std::vector<QueueWorker> consumers;
};

inline std::uint64_t xorThrough(std::uint64_t last) {
    switch (last % 4) {
    case 0:
        return last;
    case 1:
        return 1;
    case 2:
        return last + 1;
    default:
        return 0;
    }
}

inline LatencySummary summarizeWorkers(std::vector<QueueWorker>& workers) {
    std::vector<std::uint64_t> samples;
    std::size_t count = 0;
    for (const auto& worker : workers)
        count += worker.success_ns.size();
    samples.reserve(count);
    for (auto& worker : workers) {
        auto& source = worker.success_ns;
        samples.insert(samples.end(), source.begin(), source.end());
        std::vector<std::uint64_t>().swap(source);
    }
    return summarizeLatency(std::move(samples));
}

/// Payload supplies id, a constructor from id, and valid() to consume and verify its bytes.
/// Queue supplies nonblocking Push(payload) and Pop(), with bool-like success results.
/// Timers surround individual calls only; retries and validation are outside the interval.
template <bool MeasureLatency, class Queue, class Payload>
QueuePass runQueuePass(Queue& queue, const Options& options, ThreadCounts counts, std::size_t items) {
    QueuePass result;
    if (items == 0)
        return result;
    const auto total = items * counts.producers;
    const auto worker_count = counts.producers + counts.consumers;
    const auto sample_limit = options.max_samples / worker_count;
    result.producers.resize(counts.producers);
    result.consumers.resize(counts.consumers);
    if constexpr (MeasureLatency) {
        for (auto* group : {&result.producers, &result.consumers}) {
            for (auto& worker : *group) {
                // Reserve a modest starting buffer; the strict shared budget bounds further growth.
                worker.success_ns.reserve(std::min<std::size_t>(sample_limit, 4096));
            }
        }
    }
    std::atomic<bool> stop = false;
    std::atomic<bool> corrupt = false;
    std::atomic<bool> sample_overflow = false;
    std::atomic<bool> launch = false;
    Clock::time_point started;
    std::barrier start(static_cast<std::ptrdiff_t>(worker_count + 1), [&]() noexcept { started = Clock::now(); });
    std::vector<std::jthread> workers;
    workers.reserve(worker_count);

    const auto record = [&](QueueWorker& stats, Clock::time_point begin) {
        const auto end = Clock::now();
        if (stats.success_ns.size() == sample_limit) {
            sample_overflow.store(true, std::memory_order_relaxed);
            stop.store(true, std::memory_order_relaxed);
            return;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count();
        stats.success_ns.push_back(static_cast<std::uint64_t>(elapsed));
    };
    const auto await_start = [&] {
        launch.wait(false);
        if (stop.load(std::memory_order_relaxed))
            return false;
        start.arrive_and_wait();
        return true;
    };

    // On a thread creation failure, release already-created workers without entering the barrier.
    try {
        for (std::size_t consumer = 0; consumer < counts.consumers; ++consumer) {
            workers.emplace_back([&, consumer] {
                if (!await_start())
                    return;
                auto& stats = result.consumers.at(consumer);
                const auto quota = total / counts.consumers + (consumer < total % counts.consumers ? 1 : 0);
                std::size_t attempt = 0;
                while (stats.completed < quota && !stop.load(std::memory_order_relaxed)) {
                    bool sample = false;
                    Clock::time_point begin;
                    if constexpr (MeasureLatency) {
                        sample = attempt % options.sample_every == 0;
                        if (sample)
                            begin = Clock::now();
                    }
                    auto entry = queue.Pop();
                    if constexpr (MeasureLatency) {
                        if (sample && entry)
                            record(stats, begin);
                    }
                    ++attempt;
                    if (!entry) {
                        if (options.yield_on_retry)
                            std::this_thread::yield();
                        continue;
                    }
                    if (entry->id >= total || !entry->valid()) {
                        corrupt.store(true, std::memory_order_relaxed);
                        stop.store(true, std::memory_order_relaxed);
                        break;
                    }
                    ++stats.completed;
                    stats.sum += entry->id;
                    stats.xor_sum ^= entry->id;
                }
                stats.finished = Clock::now();
            });
        }
        for (std::size_t producer = 0; producer < counts.producers; ++producer) {
            workers.emplace_back([&, producer] {
                if (!await_start())
                    return;
                auto& stats = result.producers.at(producer);
                std::size_t attempt = 0;
                for (std::size_t item = 0; item < items && !stop.load(std::memory_order_relaxed); ++item) {
                    const Payload value((producer * items) + item);
                    while (!stop.load(std::memory_order_relaxed)) {
                        bool sample = false;
                        Clock::time_point begin;
                        if constexpr (MeasureLatency) {
                            sample = attempt % options.sample_every == 0;
                            if (sample)
                                begin = Clock::now();
                        }
                        const auto pushed = queue.Push(value);
                        if constexpr (MeasureLatency) {
                            if (sample && pushed)
                                record(stats, begin);
                        }
                        ++attempt;
                        if (pushed) {
                            ++stats.completed;
                            break;
                        }
                        if (options.yield_on_retry)
                            std::this_thread::yield();
                    }
                }
                stats.finished = Clock::now();
            });
        }
    } catch (...) {
        stop.store(true, std::memory_order_relaxed);
        launch.store(true);
        launch.notify_all();
        throw;
    }
    launch.store(true);
    launch.notify_all();
    start.arrive_and_wait();
    for (auto& worker : workers)
        worker.join();
    if (sample_overflow.load())
        throw std::runtime_error("Latency sample budget exceeded; increase --sample-every or --max-samples");
    if (corrupt.load())
        throw std::runtime_error("Queue returned corrupted payloads");

    std::uint64_t received = 0;
    std::uint64_t sum = 0;
    std::uint64_t xor_sum = 0;
    auto finished = started;
    for (const auto& worker : result.consumers) {
        received += worker.completed;
        sum += worker.sum;
        xor_sum ^= worker.xor_sum;
        finished = std::max(finished, worker.finished);
    }
    for (const auto& worker : result.producers) {
        finished = std::max(finished, worker.finished);
    }
    const auto n = static_cast<std::uint64_t>(total);
    const auto expected_sum = n % 2 == 0 ? (n / 2) * (n - 1) : n * ((n - 1) / 2);
    if (received != n || sum != expected_sum || xor_sum != xorThrough(n - 1) || queue.Pop())
        throw std::runtime_error("Queue count/checksum validation failed");
    result.seconds = std::chrono::duration<double>(finished - started).count();
    return result;
}

} // namespace detail

/// Separate passes keep per-call clock reads and latency sample storage out of the throughput result.
template <class Queue, class Payload>
QueueMeasurement measureQueue(const Options& options, ThreadCounts counts) {
    auto queue = std::make_unique<Queue>();
    detail::runQueuePass<false, Queue, Payload>(*queue, options, counts, options.warmup);
    const auto throughput = detail::runQueuePass<false, Queue, Payload>(*queue, options, counts, options.throughput_items);
    // Capture the process peak before allocating latency samples or sorting percentiles.
    const auto rss_peak = residentPeakBytes();
    auto latency = detail::runQueuePass<true, Queue, Payload>(*queue, options, counts, options.items);
    return {
        .messages = options.throughput_items * counts.producers,
        .seconds = throughput.seconds,
        .queue_bytes = sizeof(Queue),
        .rss_peak_bytes = rss_peak,
        .push = detail::summarizeWorkers(latency.producers),
        .pop = detail::summarizeWorkers(latency.consumers),
    };
}

} // namespace doppio::bench
