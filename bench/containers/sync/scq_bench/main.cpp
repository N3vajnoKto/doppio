#include "bench/common/benchmark.h"
#include "bench/common/isolated_run.h"
#include "bench/common/queue_benchmark.h"
#include "queues.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace doppio::bench {
namespace {

using Capacities = std::index_sequence<64, 4096, 16384>;
using PayloadSizes = std::index_sequence<32, 64, 256>;

template <std::size_t... Sizes, class Function>
QueueMeasurement dispatchSize(std::size_t requested, std::index_sequence<Sizes...>, Function&& function) {
    std::optional<QueueMeasurement> result;
    const auto found = ((requested == Sizes ? (result = function(std::integral_constant<std::size_t, Sizes>{}), true) : false) || ...);
    if (!found)
        throw std::invalid_argument("Requested size is not compiled into this benchmark");
    return *result;
}

struct Variant {
    std::string_view name;
    QueueMeasurement (*measure)(const Options&, ThreadCounts, std::size_t, std::size_t);
};

template <class Policy>
Variant variant() {
    return {
        .name = Policy::NAME,
        .measure = [](const Options& options, ThreadCounts counts, std::size_t capacity, std::size_t bytes) {
            return dispatchSize(capacity, Capacities{}, [&](auto size) {
                return dispatchSize(bytes, PayloadSizes{}, [&](auto payload_size) {
                    using Value = Payload<decltype(payload_size)::value>;
                    using Queue = Policy::template Queue<Value, decltype(size)::value>;
                    static_assert(sizeof(Value) == decltype(payload_size)::value);
                    return measureQueue<Queue, Value>(options, counts);
                });
            });
        },
    };
}

std::vector<Variant> variants() {
    // Register another policy here; the timing loop never uses virtual calls or type erasure.
    return {
        variant<Cas>(),
        variant<CasBlockInterleavedMapper>(),
        variant<CasBitReversedMapper>(),
        variant<MutexIndex>(),
        variant<ScqIndex>()
    };
}

template <std::size_t... Sizes>
void validateSizes(const std::vector<std::size_t>& requested, std::index_sequence<Sizes...>, std::string_view flag) {
    for (const auto value : requested) {
        if (!((value == Sizes) || ...))
            throw std::invalid_argument(std::string(flag) + " contains an unsupported size; use --list");
    }
}

std::vector<Variant> selectVariants(const Options& options) {
    validateSizes(options.capacities, Capacities{}, "--capacity");
    validateSizes(options.payload_bytes, PayloadSizes{}, "--payload-bytes");
    constexpr std::size_t MAX_SAMPLE_BUDGET = 16777216;
    constexpr std::size_t MAX_TIMEOUT_MS = 86400000;
    if (options.max_samples > MAX_SAMPLE_BUDGET)
        throw std::invalid_argument("--max-samples must not exceed 16777216; increase --sample-every for longer runs");
    if (options.timeout_ms > MAX_TIMEOUT_MS)
        throw std::invalid_argument("--timeout-ms must not exceed 86400000 (one day)");
    for (const auto counts : options.threads) {
        const auto total = options.items * counts.producers;
        const auto largest_quota = std::max(options.items, total / counts.consumers + (total % counts.consumers != 0 ? 1 : 0));
        const auto minimum_samples = (largest_quota - 1) / options.sample_every + 1;
        if (options.max_samples / (counts.producers + counts.consumers) < minimum_samples)
            throw std::invalid_argument("Sample budget too small for workload; increase --sample-every or --max-samples");
    }
    auto registered = variants();
    if (options.queues.empty())
        return registered;
    std::vector<Variant> selected;
    for (const auto& name : options.queues) {
        const auto found = std::ranges::find(registered, name, &Variant::name);
        if (found == registered.end())
            throw std::invalid_argument("Unknown queue: " + name + "; use --list");
        if (std::ranges::find(selected, name, &Variant::name) != selected.end())
            throw std::invalid_argument("Duplicate queue: " + name);
        selected.push_back(*found);
    }
    return selected;
}

std::string number(double value, int precision = 2) {
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed << std::setprecision(precision) << value;
    return stream.str();
}

struct Reports {
    Table performance{{"Queue", "P:C", "Cap", "Bytes", "Run", "Time ms", "Mmsg/s", "Queue KiB", "RSS MiB", "Status"}};
    Table latency{{"Queue", "P:C", "Cap", "Bytes", "Run", "Call", "Samples", "Mean ns", "p50 ns", "p95 ns", "p99 ns"}};
    Table csv{
        {"queue",
         "producers",
         "consumers",
         "capacity",
         "payload_bytes",
         "repeat",
         "latency_items_per_producer",
         "throughput_items_per_producer",
         "warmup_per_producer",
         "sample_every",
         "backoff",
         "elapsed_seconds",
         "messages_per_second",
         "queue_bytes",
         "rss_peak_bytes",
         "call",
         "samples",
         "mean_ns",
         "p50_ns",
         "p95_ns",
         "p99_ns",
         "max_ns",
         "status"}
    };

    void
    add(std::string_view name,
        ThreadCounts counts,
        std::size_t capacity,
        std::size_t bytes,
        std::size_t repeat,
        const Options& options,
        const IsolatedResult& result) {
        const auto& value = result.measurement;
        const auto good = result.error.empty();
        const auto rate = good && value.seconds > 0 ? static_cast<double>(value.messages) / value.seconds : 0;
        const auto status = good ? std::string("ok") : result.error;
        const std::vector<std::string> identity{
            std::string(name),
            std::to_string(counts.producers) + ':' + std::to_string(counts.consumers),
            std::to_string(capacity),
            std::to_string(bytes),
            std::to_string(repeat)
        };
        auto performance_row = identity;
        for (const auto& cell : std::vector<std::string>{
                 good ? number(value.seconds * 1000) : "-",
                 good ? number(rate / 1000000) : "-",
                 good ? number(static_cast<double>(value.queue_bytes) / 1024) : "-",
                 good ? number(static_cast<double>(value.rss_peak_bytes) / (1024 * 1024)) : "-",
                 status
             })
            performance_row.push_back(cell);
        performance.addRow(std::move(performance_row));

        const auto add_latency = [&](const std::string& call, const LatencySummary& sample) {
            const auto sampled = good && sample.samples != 0;
            const auto metric = [&](double metric_value) {
                return sampled ? number(metric_value) : "-";
            };
            auto row = identity;
            for (const auto& cell : std::vector<std::string>{
                     call,
                     std::to_string(sample.samples),
                     metric(sample.mean_ns),
                     metric(sample.p50_ns),
                     metric(sample.p95_ns),
                     metric(sample.p99_ns)
                 })
                row.push_back(cell);
            latency.addRow(std::move(row));
            csv.addRow(
                {std::string(name),
                 std::to_string(counts.producers),
                 std::to_string(counts.consumers),
                 std::to_string(capacity),
                 std::to_string(bytes),
                 std::to_string(repeat),
                 std::to_string(options.items),
                 std::to_string(options.throughput_items),
                 std::to_string(options.warmup),
                 std::to_string(options.sample_every),
                 options.yield_on_retry ? "yield" : "spin",
                 good ? number(value.seconds, 9) : "",
                 good ? number(rate, 6) : "",
                 good ? std::to_string(value.queue_bytes) : "",
                 good ? std::to_string(value.rss_peak_bytes) : "",
                 call,
                 std::to_string(sample.samples),
                 sampled ? number(sample.mean_ns, 6) : "",
                 sampled ? number(sample.p50_ns) : "",
                 sampled ? number(sample.p95_ns) : "",
                 sampled ? number(sample.p99_ns) : "",
                 sampled ? number(sample.max_ns) : "",
                 status}
            );
        };
        add_latency("Push", value.push);
        add_latency("Pop", value.pop);
    }
};

template <std::size_t... Sizes>
void printSizes(std::string_view label, std::index_sequence<Sizes...>) {
    std::cout << label;
    bool first = true;
    for (const auto size : std::array{Sizes...}) {
        std::cout << (first ? "" : ", ") << size;
        first = false;
    }
    std::cout << '\n';
}

void printVariants() {
    std::cout << "Queue variants:\n";
    for (const auto& entry : variants())
        std::cout << "  " << entry.name << '\n';
    printSizes("Capacities: ", Capacities{});
    printSizes("Payload bytes (including id): ", PayloadSizes{});
}

int run(int argc, char** argv) {
    const auto options = parseOptions(argc, argv);
    if (options.help) {
        std::cout << "SCQ comparison benchmark: separate throughput and per-call latency passes.\n";
        printHelp(std::cout);
        printVariants();
        return 0;
    }
    if (options.list) {
        printVariants();
        return 0;
    }
    const auto selected = selectVariants(options);
    std::ofstream csv_file;
    if (options.csv) {
        csv_file.exceptions(std::ios::failbit | std::ios::badbit);
        csv_file.open(*options.csv, std::ios::binary | std::ios::trunc);
    }
#ifndef NDEBUG
    std::cerr << "Note: this is a debug build; use -DCMAKE_BUILD_TYPE=Release for performance comparisons.\n";
#endif
    std::cout << "Throughput: completed messages/s, without per-call timers.\n"
                 "Latency: mean and nearest-rank percentiles of successful individual Push and Pop calls.\n"
                 "Memory: exact fixed queue size and process peak RSS through the throughput pass (before latency buffers).\n"
                 "RSS includes threads and the harness. Payload generation/validation is included in throughput.\n"
              << "Throughput items/producer: " << options.throughput_items << "; latency items/producer: " << options.items
              << "; warmup: " << options.warmup << "; time every " << options.sample_every
              << " call(s); backoff: " << (options.yield_on_retry ? "yield" : "spin") << '\n';
    std::cout.flush();
    Reports reports;
    bool failed = false;
    for (const auto capacity : options.capacities) {
        for (const auto bytes : options.payload_bytes) {
            for (const auto counts : options.threads) {
                for (std::size_t repeat = 0; repeat < options.repeats; ++repeat) {
                    // Rotate execution order to reduce a systematic first/last-variant bias.
                    for (std::size_t offset = 0; offset < selected.size(); ++offset) {
                        const auto& entry = selected.at((repeat + offset) % selected.size());
                        std::cerr << "Running " << entry.name << ' ' << counts.producers << ':' << counts.consumers << " cap=" << capacity
                                  << " bytes=" << bytes << " repeat=" << repeat + 1 << '\n';
                        const auto result =
                            runIsolated([&] { return entry.measure(options, counts, capacity, bytes); }, options.timeout_ms);
                        reports.add(entry.name, counts, capacity, bytes, repeat + 1, options, result);
                        failed = failed || !result.error.empty();
                    }
                }
            }
        }
    }
    std::cout << "\nThroughput and memory (one row per trial)\n";
    reports.performance.print(std::cout);
    std::cout << "\nIndividual-call latency (ns; '-' means no sampled calls in that category)\n";
    reports.latency.print(std::cout);
    if (options.csv) {
        reports.csv.writeCsv(csv_file);
        csv_file.close();
        std::cout << "\nCSV: " << options.csv->string() << '\n';
    }
    return failed ? 1 : 0;
}

} // namespace
} // namespace doppio::bench

int main(int argc, char** argv) {
    try {
        return doppio::bench::run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "scq_bench: " << error.what() << '\n';
        return 1;
    }
}
