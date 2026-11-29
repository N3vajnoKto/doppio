#include "bench/common/isolated_run.h"
#include "bench/common/queue_benchmark.h"
#include "bench/containers/sync/scq_bench/queues.h"

#include <gtest/gtest.h>

#include <chrono>
#include <stdexcept>
#include <thread>

namespace {

TEST(QueueBenchmark, MeasuresIndividualCallsWithUnevenConsumerQuotas) {
    using Payload = doppio::bench::Payload<32>;
    using Queue = doppio::bench::Cas::Queue<Payload, 64>;
    doppio::bench::Options options;
    options.items = 7;
    options.throughput_items = 11;
    options.warmup = 3;
    options.sample_every = 1;
    const auto result = doppio::bench::measureQueue<Queue, Payload>(options, {.producers = 2, .consumers = 3});
    EXPECT_EQ(result.messages, 22);
    EXPECT_GT(result.seconds, 0);
    EXPECT_EQ(result.queue_bytes, sizeof(Queue));
    EXPECT_EQ(result.push.samples, 14);
    EXPECT_EQ(result.pop.samples, 14);
    for (const auto& summary : {result.push, result.pop}) {
        EXPECT_LE(summary.p50_ns, summary.p95_ns);
        EXPECT_LE(summary.p95_ns, summary.p99_ns);
        EXPECT_LE(summary.p99_ns, summary.max_ns);
        EXPECT_LE(summary.mean_ns, summary.max_ns);
    }
}

TEST(QueueBenchmark, HandlesMoreConsumersThanMessages) {
    using Payload = doppio::bench::Payload<32>;
    using Queue = doppio::bench::MutexIndex::Queue<Payload, 64>;
    doppio::bench::Options options;
    options.items = 1;
    options.throughput_items = 1;
    options.warmup = 0;
    const auto result = doppio::bench::measureQueue<Queue, Payload>(options, {.producers = 1, .consumers = 3});
    EXPECT_EQ(result.messages, 1);
    EXPECT_EQ(result.push.samples, 1);
    EXPECT_EQ(result.pop.samples, 1);
}

TEST(QueueBenchmark, RejectsSampleOverflowInsteadOfReportingBiasedPercentiles) {
    using Payload = doppio::bench::Payload<32>;
    using Queue = doppio::bench::Cas::Queue<Payload, 64>;
    doppio::bench::Options options;
    options.items = 100;
    options.throughput_items = 100;
    options.warmup = 0;
    options.max_samples = 2;
    EXPECT_THROW((doppio::bench::measureQueue<Queue, Payload>(options, {.producers = 1, .consumers = 1})), std::runtime_error);
}

#if defined(__unix__) || defined(__APPLE__)
TEST(QueueBenchmark, IsolatedTrialPreservesMeasurementsAndExceptions) {
    const auto success = doppio::bench::runIsolated([] { return doppio::bench::QueueMeasurement{.messages = 42}; }, 1000);
    EXPECT_TRUE(success.error.empty());
    EXPECT_EQ(success.measurement.messages, 42);
    const auto failure =
        doppio::bench::runIsolated([]() -> doppio::bench::QueueMeasurement { throw std::runtime_error("deliberate failure"); }, 1000);
    EXPECT_EQ(failure.error, "deliberate failure");
    const auto empty_failure = doppio::bench::runIsolated([]() -> doppio::bench::QueueMeasurement { throw std::runtime_error(""); }, 1000);
    EXPECT_FALSE(empty_failure.error.empty());
}

TEST(QueueBenchmark, TerminatesAnUnresponsiveTrial) {
    const auto result = doppio::bench::runIsolated(
        [] {
            std::this_thread::sleep_for(std::chrono::seconds(10));
            return doppio::bench::QueueMeasurement{};
        },
        10
    );
    EXPECT_EQ(result.error, "timeout");
}
#endif

} // namespace
