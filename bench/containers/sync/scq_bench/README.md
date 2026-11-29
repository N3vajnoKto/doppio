# SCQ benchmark

Build a separate optimized executable without downloading or building GoogleTest:

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-release --target scq_bench --parallel
./build-release/bench/containers/sync/scq_bench --help
```

Compare all registered queues under several producer/consumer configurations:

```sh
./build-release/bench/containers/sync/scq_bench \
  --threads 1:1,4:1,1:4,4:4 \
  --capacity 64,1024 \
  --payload-bytes 64 \
  --throughput-items 1000000 --items 100000 --warmup 10000 --repeats 5 \
  --sample-every 1 --csv results.csv
```

`--threads P:C,...` specifies producers and consumers separately. Capacities,
thread configurations and payload sizes form a Cartesian product. `--throughput-items`,
`--items` (latency) and `--warmup` count messages **per producer**. Throughput defaults
to 1,000,000 messages per producer, latency to 100,000, with five independent trials. Each configuration and repetition runs
in a fresh child process. The program currently requires Linux or macOS.

Use `--list` to see available variants and compiled sizes. Current variants are:

| Name | Payload slot mapper | Index queue |
| --- | --- | --- |
| `cas` | Identity | `CasIndexRingBuffer`, identity mapper |
| `cas-payload-strided` | `(index * 17) & (capacity - 1)` | `CasIndexRingBuffer`, identity mapper |
| `cas-index-strided` | Identity | `CasIndexRingBuffer`, strided mapper |
| `cas-index-block64` | Identity | `CasIndexRingBuffer`, block transpose with B=64, stride=8 |
| `cas-index-block256` | Identity | `CasIndexRingBuffer`, block transpose with B=256, stride=8 |
| `cas-payload-block256` | Block transpose with B=256, stride=2 | `CasIndexRingBuffer`, identity mapper |
| `mutex-index` | Identity | Fixed-capacity index ring protected by a mutex |
| `scq-index` | Identity | `SCQIndexRingBuffer`, identity mapper |

Select a subset with `--queues cas,mutex-index`. Compiled capacities are 64, 1024
and 16384; payload sizes are 32, 64 and 256 bytes, including the 8-byte message ID.
These are template parameters, so additional sizes require recompiling. Payloads
contain inline data, with no dynamically allocated strings or buffers.

`BlockInterleavedMapper<S, B, Stride>` permutes indices inside consecutive blocks
of B elements. S, B and Stride must be powers of two, with Stride <= B <= S.
For B=64 and Stride=8, its order is `0,8,16,...,56,1,9,...,57,...,63`,
then `64,72,...`. Every slot is visited exactly once; blocks remain consecutive.
The benchmark caps B at the queue capacity for smaller buffers.

Stride is measured in elements: 8 for 8-byte index slots gives 64-byte spacing;
2 for 32-byte payloads also gives 64-byte spacing. This is a tuning choice,
not a portable assumption about cache-line size or alignment. Larger B spreads
concurrent operations over more cache lines while increasing the working window.
The mapping does not remove contention on shared head/tail counters. It does not
guarantee cache-line separation at block boundaries or between producers and
consumers with arbitrary distances. Compare performance on the target machine.

## Measurement definitions

Each trial performs three phases on the same queue:

1. Warmup, with no individual-call timers (`--warmup 0` disables it).
2. Throughput, with no individual-call timers or latency sample allocations.
3. Latency, with timers immediately around individual `Push` and `Pop` calls.

Threads synchronize before each pass. Thread creation and joining are excluded
from the measured duration; the end is the last worker's finish timestamp.
Consumers have predetermined quotas, including remainders for uneven thread
counts, so there is no shared atomic message counter in the hot path.

**Throughput** is successfully transferred messages divided by elapsed wall time.
The table displays millions of messages per second and the measured duration in milliseconds.
Each row is one independent throughput observation. Increase `--throughput-items`
until trials last at least several hundred milliseconds; for fast queues, aim for
roughly one second. Use `--repeats 5` or more to assess run-to-run variation.
`--sample-every` affects only latency and does not change throughput workload size. One transferred message means
one successful Push and one successful Pop. Failed attempts do not increase the
numerator. Full/empty responses are retried but are not reported as separate metrics.
Payload construction, full-body validation, retry backoff and scheduling are part
of this workload. The benchmark checks IDs, payload bytes, total count, ID sum and
XOR; these checks are a sanity check, not a proof of linearizability.

**Latency** is the duration of a single call. The timer excludes payload creation,
validation, backoff, sampling-vector insertion and previous retries. It includes
work inside the call, such as lock contention, retries inside an index queue,
preemption and clock-reading overhead. It is **not** enqueue-to-dequeue latency.

The latency table reports arithmetic mean and p50/p95/p99 separately for successful
Push and successful Pop calls. Full/empty responses are excluded from latency
statistics and do not consume the sample budget.

Percentiles use nearest rank: sorted sample at `ceil(percentile * count)`.
`--sample-every 1` records every successful call. Larger values time every Nth
attempt independently in each thread and retain it only if it succeeds; this reduces measurement overhead, but can
miss rare events or correlate with periodic workloads. Sample counts are always
shown, and missing categories display `-`, not a zero-nanosecond latency.
A p99 based on very few samples is not a reliable tail estimate.

Raw latency storage is bounded by `--max-samples` (default 8,388,608; maximum
16,777,216), divided equally among workers. Only successful calls use each
worker's quota. If a worker exceeds its quota the trial fails rather than silently
truncating its distribution. Increase `--sample-every` or `--max-samples` if needed.
Vector capacity and sorting can temporarily use more memory than the raw samples.

**Memory** has two distinct measurements:

- `Queue KiB`: `sizeof(Queue)`, including payload storage, both index queues and
  synchronization members. It is the complete fixed object size for the included
  variants; for a new queue with heap allocations it does not count those allocations.
- `RSS MiB`: process peak resident memory from initialization through the throughput
  pass, captured **before** the latency pass allocates samples. This includes the
  executable, harness, thread stacks, allocator state and inherited process pages.
  It is not queue-only memory. Each trial uses a new process so the preceding trial's
  RSS high-water mark is not reused; the parent process baseline still contributes.

Clock reads and sample recording affect contention in the latency pass. Its values
should not be interpreted as the latency distribution of the uninstrumented
throughput pass. Repetitions are displayed separately; percentiles are not averaged
across runs. Execution order rotates between repetitions to reduce ordering bias.

## Output and failure handling

The terminal shows two comparison tables: throughput/memory and per-call latency.
`--csv PATH` saves their data in one normalized CSV, with one row per
queue/configuration/repetition/call. Configuration and throughput/memory
columns repeat for Push and Pop. CSV numbers are locale-independent;
commas, quotes and newlines are escaped. An existing output file is overwritten.

`--backoff yield` yields after a full/empty result; `spin` retries immediately.
`--timeout-ms` bounds the **whole trial**, including warmup and both measurement
passes. The parent terminates a child that exceeds this limit, including one stuck
inside a queue call. Failed trials remain in the report with an explanatory status
and empty CSV measurement fields. The program exits nonzero if any trial fails.

Measurements depend on CPU frequency, scheduling, available cores and other system
activity. Use a Release build and consistent conditions. No affinity or frequency
controls are changed automatically.

## Adding queues and sizes

Add a policy to `queues.h` and register it in `variants()` in `main.cpp`:

```cpp
struct MyVariant {
    static constexpr std::string_view NAME = "my-variant";

    template <class T, std::size_t Capacity>
    using Queue = containers::sync::SCQ<T, Capacity, MyMapper<Capacity>, MyIndexQueue<Capacity>>;
};

// In variants():
variant<MyVariant>()
```

`Queue` can also name another queue implementation or adapter. The common runner
expects `Push(const Payload&)` and `Pop()` with expected-like results supporting
`has_value()`, boolean conversion and dereferencing the popped payload. A failed
Push means full and a failed Pop means empty. Both calls must be safe for multiple
producers/consumers. There is no virtual dispatch in the timed loop.

Edit the `Capacities` / `PayloadSizes` index sequences to add template instantiations;
`--list` and validation use those same sequences. The shared runner, CLI parser,
statistics, isolation, tables and CSV code require no changes when adding a policy.

## Shared infrastructure and CMake discovery

`bench/common/benchmark.h` contains options, latency summaries and the ASCII/CSV
table. `queue_benchmark.h` contains the reusable queue workload, and
`isolated_run.h` implements process isolation and timeouts. They are header-only.

`cmake/Benchmarks.cmake` discovers executables automatically:

- A directory containing `main.cpp` creates a target named after that directory.
  Its `.cpp` sources and descendant helpers belong to that target, stopping at
  nested directories with their own `main.cpp`.
- A `.cpp` outside any such directory creates a standalone target named after
  the file stem.
- `bench/common` is reserved for reusable support and is excluded from discovery.

Target names must be unique. Output paths mirror the source tree: this target is
`build/bench/containers/sync/scq_bench`. An ancestor benchmark with nested programs
keeps its executable inside its output directory to avoid a file/directory collision.
Use `-DDOPPIO_BUILD_BENCHMARKS=OFF` to build only the usual project targets.
