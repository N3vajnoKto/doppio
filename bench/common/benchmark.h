#pragma once

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace doppio::bench {

struct ThreadCounts {
    std::size_t producers;
    std::size_t consumers;
};

struct Options {
    std::vector<ThreadCounts> threads{{1, 1}, {2, 2}, {4, 4}, {6, 6}, {8, 8}};
    std::vector<std::size_t> capacities{4096};
    std::vector<std::size_t> payload_bytes{32};
    std::vector<std::string> queues;
    std::size_t items = 100000;
    std::size_t throughput_items = 1000000;
    std::size_t warmup = 10000;
    std::size_t repeats = 5;
    std::size_t sample_every = 1;
    std::size_t max_samples = 8388608;
    std::size_t timeout_ms = 30000;
    bool yield_on_retry = true;
    std::optional<std::filesystem::path> csv;
    bool help = false;
    bool list = false;
};

namespace detail {

inline std::size_t parseNumber(std::string_view text, std::string_view option, bool allow_zero = false) {
    std::size_t number = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), number);
    if (text.empty() || result.ec != std::errc{} || result.ptr != text.data() + text.size() || (!allow_zero && number == 0)) {
        throw std::invalid_argument(std::string(option) + " requires " + (allow_zero ? "a nonnegative" : "a positive") + " integer");
    }
    return number;
}

inline std::vector<std::string_view> splitList(std::string_view text, std::string_view option) {
    std::vector<std::string_view> values;
    while (true) {
        const auto separator = text.find(',');
        const auto value = text.substr(0, separator);
        if (value.empty())
            throw std::invalid_argument(std::string(option) + " contains an empty list entry");
        values.push_back(value);
        if (separator == std::string_view::npos)
            return values;
        text.remove_prefix(separator + 1);
    }
}

inline std::vector<std::size_t> parseNumbers(std::string_view text, std::string_view option) {
    std::vector<std::size_t> values;
    for (const auto value : splitList(text, option))
        values.push_back(parseNumber(value, option));
    return values;
}

inline std::vector<ThreadCounts> parseThreads(std::string_view text) {
    constexpr std::size_t MAX_THREADS = 256;
    std::vector<ThreadCounts> threads;
    for (const auto value : splitList(text, "--threads")) {
        const auto separator = value.find(':');
        if (separator == std::string_view::npos)
            throw std::invalid_argument("--threads requires producer:consumer pairs, for example 1:1,4:1,4:4");
        const auto producers = parseNumber(value.substr(0, separator), "--threads");
        const auto consumers = parseNumber(value.substr(separator + 1), "--threads");
        if (producers >= MAX_THREADS || consumers > MAX_THREADS - producers)
            throw std::invalid_argument("--threads permits at most 256 total threads per scenario");
        threads.push_back({.producers = producers, .consumers = consumers});
    }
    return threads;
}

inline std::string displayCell(std::string_view text) {
    std::string result;
    for (const char character : text) {
        switch (character) {
        case '\n':
            result += "\\n";
            break;
        case '\r':
            result += "\\r";
            break;
        case '\t':
            result += "\\t";
            break;
        default:
            result += character;
            break;
        }
    }
    return result;
}

inline void writeCsvCell(std::ostream& output, std::string_view value) {
    if (value.find_first_of(",\"\r\n") == std::string_view::npos) {
        output << value;
        return;
    }
    output << '"';
    for (const char character : value) {
        if (character == '"')
            output << '"';
        output << character;
    }
    output << '"';
}

} // namespace detail

/// Parse shared benchmark options; concrete benchmarks validate their registered types and sizes.
inline Options parseOptions(int argc, char** argv) {
    Options options;
    std::vector<std::string_view> seen;
    for (int index = 1; index < argc; ++index) {
        const std::string_view option = argv[index];
        if (std::ranges::find(seen, option) != seen.end())
            throw std::invalid_argument("Duplicate option: " + std::string(option));
        seen.push_back(option);
        if (option == "--help") {
            options.help = true;
            continue;
        }
        if (option == "--list") {
            options.list = true;
            continue;
        }
        if (index + 1 == argc || std::string_view(argv[index + 1]).starts_with("--"))
            throw std::invalid_argument("Missing value for " + std::string(option));
        const std::string_view value = argv[++index];
        if (option == "--threads") {
            options.threads = detail::parseThreads(value);
        } else if (option == "--capacity") {
            options.capacities = detail::parseNumbers(value, option);
        } else if (option == "--payload-bytes") {
            options.payload_bytes = detail::parseNumbers(value, option);
        } else if (option == "--queues") {
            for (const auto name : detail::splitList(value, option))
                options.queues.emplace_back(name);
        } else if (option == "--items") {
            options.items = detail::parseNumber(value, option);
        } else if (option == "--throughput-items") {
            options.throughput_items = detail::parseNumber(value, option);
        } else if (option == "--warmup") {
            options.warmup = detail::parseNumber(value, option, true);
        } else if (option == "--repeats") {
            options.repeats = detail::parseNumber(value, option);
        } else if (option == "--sample-every") {
            options.sample_every = detail::parseNumber(value, option);
        } else if (option == "--max-samples") {
            options.max_samples = detail::parseNumber(value, option);
        } else if (option == "--timeout-ms") {
            options.timeout_ms = detail::parseNumber(value, option);
        } else if (option == "--backoff") {
            if (value != "yield" && value != "spin")
                throw std::invalid_argument("--backoff must be yield or spin");
            options.yield_on_retry = value == "yield";
        } else if (option == "--csv") {
            if (value.empty())
                throw std::invalid_argument("--csv requires a nonempty path");
            options.csv = std::filesystem::path(value);
        } else {
            throw std::invalid_argument("Unknown option: " + std::string(option));
        }
    }
    for (const auto counts : options.threads) {
        const auto limit = std::numeric_limits<std::size_t>::max() / counts.producers;
        if (options.items > limit || options.throughput_items > limit || options.warmup > limit)
            throw std::invalid_argument("The total item count overflows size_t");
    }
    return options;
}

inline void printHelp(std::ostream& output) {
    output << "Options:\n"
              "  --threads P:C,...       Producer:consumer scenarios (default 1:1,2:2,4:4,6:6,8:8; max 256 threads)\n"
              "  --capacity N,...        Queue capacities (default 4096; must be compiled in)\n"
              "  --payload-bytes N,...   Payload sizes (default 32; must be compiled in)\n"
              "  --queues NAME,...       Queue variants to compare (default all)\n"
              "  --items N               Latency messages per producer (default 100000)\n"
              "  --throughput-items N    Throughput messages per producer (default 1000000)\n"
              "  --warmup N              Messages per producer before measuring (default 10000; 0 disables)\n"
              "  --repeats N             Measured trials per configuration (default 5)\n"
              "  --sample-every N        Time every N attempted calls in the latency pass (default 1)\n"
              "  --max-samples N         Total sample budget, divided among workers (default 8388608)\n"
              "  --timeout-ms N          Time limit per trial (default 30000)\n"
              "  --backoff yield|spin    Behavior after full/empty responses (default yield)\n"
              "  --csv PATH              Save the comparison table as CSV\n"
              "  --list                  List available queue variants and sizes\n"
              "  --help                  Show this help\n";
}

/// A small ASCII table with lossless CSV export. Table cells are stored as unformatted strings.
class Table {
public:
    explicit Table(std::vector<std::string> headers_)
        : headers(std::move(headers_)) {
        if (headers.empty())
            throw std::invalid_argument("A table needs at least one column");
    }

    void addRow(std::vector<std::string> row) {
        if (row.size() != headers.size())
            throw std::invalid_argument("A table row must match the number of columns");
        rows.push_back(std::move(row));
    }

    void print(std::ostream& output) const {
        std::vector<std::size_t> widths;
        widths.reserve(headers.size());
        for (const auto& header : headers)
            widths.push_back(detail::displayCell(header).size());
        for (const auto& row : rows) {
            for (std::size_t column = 0; column < row.size(); ++column)
                widths.at(column) = std::max(widths.at(column), detail::displayCell(row.at(column)).size());
        }
        const auto separator = [&] {
            output << '+';
            for (const auto width : widths)
                output << std::string(width + 2, '-') << '+';
            output << '\n';
        };
        const auto print_row = [&](const std::vector<std::string>& row) {
            output << '|';
            for (std::size_t column = 0; column < row.size(); ++column) {
                const auto cell = detail::displayCell(row.at(column));
                output << ' ' << cell << std::string(widths.at(column) - cell.size() + 1, ' ') << '|';
            }
            output << '\n';
        };
        separator();
        print_row(headers);
        separator();
        for (const auto& row : rows)
            print_row(row);
        separator();
    }

    void writeCsv(std::ostream& output) const {
        const auto write_row = [&](const std::vector<std::string>& row) {
            bool first = true;
            for (const auto& cell : row) {
                if (!first)
                    output << ',';
                detail::writeCsvCell(output, cell);
                first = false;
            }
            output << "\r\n";
        };
        write_row(headers);
        for (const auto& row : rows)
            write_row(row);
    }

private:
    std::vector<std::string> headers;
    std::vector<std::vector<std::string>> rows;
};

struct LatencySummary {
    std::size_t samples = 0;
    double mean_ns = 0;
    double p50_ns = 0;
    double p95_ns = 0;
    double p99_ns = 0;
    double max_ns = 0;
};

/// Percentiles use the nearest-rank definition; empty samples produce an all-zero summary.
inline LatencySummary summarizeLatency(std::vector<std::uint64_t> samples) {
    if (samples.empty())
        return {};
    std::ranges::sort(samples);
    long double sum = 0;
    for (const auto value : samples)
        sum += value;
    const auto percentile = [&](std::size_t percent) {
        constexpr std::size_t WHOLE = 100;
        // Split the multiplication to avoid overflowing when converting a sample count to a rank.
        const auto rank = (samples.size() / WHOLE) * percent + ((samples.size() % WHOLE) * percent + WHOLE - 1) / WHOLE;
        return static_cast<double>(samples.at(rank - 1));
    };
    return {
        .samples = samples.size(),
        .mean_ns = static_cast<double>(sum / samples.size()),
        .p50_ns = percentile(50),
        .p95_ns = percentile(95),
        .p99_ns = percentile(99),
        .max_ns = static_cast<double>(samples.back()),
    };
}

} // namespace doppio::bench
