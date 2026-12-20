#include "bench/common/benchmark.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace {

doppio::bench::Options parse(std::initializer_list<std::string> arguments) {
    std::vector<std::string> storage{"benchmark"};
    storage.insert(storage.end(), arguments.begin(), arguments.end());
    std::vector<char*> argv;
    argv.reserve(storage.size());
    for (auto& value : storage)
        argv.push_back(value.data());
    return doppio::bench::parseOptions(static_cast<int>(argv.size()), argv.data());
}

TEST(BenchmarkOptions, ParsesScenariosAndMeasurementSettings) {
    const auto options = parse({
        "--threads",
        "1:1,4:1,1:4",
        "--capacity",
        "64,1024",
        "--payload-bytes",
        "32,256",
        "--queues",
        "first,second",
        "--items",
        "2000",
        "--warmup",
        "0",
        "--repeats",
        "2",
        "--sample-every",
        "4",
        "--throughput-items",
        "3000",
        "--max-samples",
        "100000",
        "--timeout-ms",
        "5000",
        "--backoff",
        "spin",
        "--csv",
        "results with spaces.csv",
    });
    ASSERT_EQ(options.threads.size(), 3);
    EXPECT_EQ(options.threads.at(1).producers, 4);
    EXPECT_EQ(options.threads.at(1).consumers, 1);
    EXPECT_EQ(options.threads.at(2).producers, 1);
    EXPECT_EQ(options.threads.at(2).consumers, 4);
    EXPECT_EQ(options.capacities, (std::vector<std::size_t>{64, 1024}));
    EXPECT_EQ(options.payload_bytes, (std::vector<std::size_t>{32, 256}));
    EXPECT_EQ(options.queues, (std::vector<std::string>{"first", "second"}));
    EXPECT_EQ(options.items, 2000);
    EXPECT_EQ(options.throughput_items, 3000);
    EXPECT_EQ(options.warmup, 0);
    EXPECT_EQ(options.repeats, 2);
    EXPECT_EQ(options.sample_every, 4);
    EXPECT_EQ(options.max_samples, 100000);
    EXPECT_EQ(options.timeout_ms, 5000);
    EXPECT_FALSE(options.yield_on_retry);
    ASSERT_TRUE(options.csv.has_value());
    EXPECT_EQ(options.csv->string(), "results with spaces.csv");
}

TEST(BenchmarkOptions, RejectsMalformedAndAmbiguousArguments) {
    for (const auto* value : {"0", "-1", "+1", "1x", " 1", "184467440737095516160"}) {
        SCOPED_TRACE(value);
        EXPECT_THROW(parse({"--items", value}), std::invalid_argument);
    }
    EXPECT_THROW(parse({"--missing", "value"}), std::invalid_argument);
    EXPECT_THROW(parse({"--items"}), std::invalid_argument);
    EXPECT_THROW(parse({"--items", "--help"}), std::invalid_argument);
    EXPECT_THROW(parse({"--items", "1", "--items", "2"}), std::invalid_argument);
    EXPECT_THROW(parse({"--capacity", "64,"}), std::invalid_argument);
    EXPECT_THROW(parse({"--queues", "first,,second"}), std::invalid_argument);
    EXPECT_THROW(parse({"--payload-bytes", ""}), std::invalid_argument);
    EXPECT_THROW(parse({"--csv", ""}), std::invalid_argument);
    EXPECT_THROW(parse({"--backoff", "sleep"}), std::invalid_argument);
    EXPECT_TRUE(parse({"--help"}).help);
    EXPECT_TRUE(parse({"--list"}).list);
}

TEST(BenchmarkOptions, RejectsInvalidThreadCountsAndTotalItemOverflow) {
    for (const auto* value : {"0:1", "1:0", "1", "1:2:3", "256:1", "128:129"}) {
        SCOPED_TRACE(value);
        EXPECT_THROW(parse({"--threads", value}), std::invalid_argument);
    }
    EXPECT_NO_THROW(parse({"--threads", "128:128"}));
    const auto maximum = std::to_string(std::numeric_limits<std::size_t>::max());
    EXPECT_THROW(parse({"--threads", "2:1", "--items", maximum}), std::invalid_argument);
    EXPECT_THROW(parse({"--threads", "2:1", "--warmup", maximum}), std::invalid_argument);
    EXPECT_THROW(parse({"--threads", "2:1", "--throughput-items", maximum}), std::invalid_argument);
}

TEST(BenchmarkTable, ExportsCsvWithoutLosingSpecialCharacters) {
    doppio::bench::Table table({"Queue", "Value"});
    table.addRow({"plain", "12"});
    table.addRow({"comma,name", "quote\"value"});
    table.addRow({"line\nfeed", "carriage\rreturn"});
    table.addRow({"empty", ""});
    std::ostringstream csv;
    table.writeCsv(csv);
    EXPECT_EQ(
        csv.str(),
        "Queue,Value\r\nplain,12\r\n\"comma,name\",\"quote\"\"value\"\r\n\"line\nfeed\",\"carriage\rreturn\"\r\nempty,\r\n"
    );
}

TEST(BenchmarkTable, AlignsColumnsAndValidatesRowWidth) {
    doppio::bench::Table table({"Queue", "Rate"});
    table.addRow({"long name", "12"});
    std::ostringstream output;
    table.print(output);
    EXPECT_EQ(
        output.str(),
        "+-----------+------+\n| Queue     | Rate |\n+-----------+------+\n| long name | 12   |\n+-----------+------+\n"
    );
    EXPECT_THROW(table.addRow({"missing"}), std::invalid_argument);
    EXPECT_THROW(table.addRow({"too", "many", "cells"}), std::invalid_argument);
    EXPECT_THROW((doppio::bench::Table({})), std::invalid_argument);
}

TEST(BenchmarkLatency, ComputesNearestRankPercentilesAndMean) {
    std::vector<std::uint64_t> samples;
    for (std::uint64_t value = 100; value > 0; --value)
        samples.push_back(value);
    const auto summary = doppio::bench::summarizeLatency(samples);
    EXPECT_EQ(summary.samples, 100);
    EXPECT_DOUBLE_EQ(summary.mean_ns, 50.5);
    EXPECT_DOUBLE_EQ(summary.p50_ns, 50);
    EXPECT_DOUBLE_EQ(summary.p95_ns, 95);
    EXPECT_DOUBLE_EQ(summary.p99_ns, 99);
    EXPECT_DOUBLE_EQ(summary.max_ns, 100);
    const auto small = doppio::bench::summarizeLatency({30, 10, 20});
    EXPECT_DOUBLE_EQ(small.p50_ns, 20);
    EXPECT_DOUBLE_EQ(small.p95_ns, 30);
    EXPECT_DOUBLE_EQ(small.p99_ns, 30);
}

TEST(BenchmarkLatency, HandlesEmptySingleAndLargeSamples) {
    const auto empty = doppio::bench::summarizeLatency({});
    EXPECT_EQ(empty.samples, 0);
    EXPECT_DOUBLE_EQ(empty.mean_ns, 0);
    EXPECT_DOUBLE_EQ(empty.p99_ns, 0);
    const auto single = doppio::bench::summarizeLatency({42});
    EXPECT_EQ(single.samples, 1);
    EXPECT_DOUBLE_EQ(single.p50_ns, 42);
    EXPECT_DOUBLE_EQ(single.p95_ns, 42);
    EXPECT_DOUBLE_EQ(single.p99_ns, 42);
    const auto maximum = std::numeric_limits<std::uint64_t>::max();
    const auto large = doppio::bench::summarizeLatency({maximum, maximum});
    EXPECT_DOUBLE_EQ(large.mean_ns, static_cast<double>(maximum));
}

} // namespace
