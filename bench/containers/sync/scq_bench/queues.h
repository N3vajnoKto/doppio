#pragma once

#include "containers/sync/scq.h"
#include "utils/index_mapper.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string_view>

namespace doppio::bench {

/// A fixed payload whose full body is checked by consumers, including in optimized builds.
template <std::size_t Bytes>
struct Payload {
    static_assert(Bytes >= sizeof(std::uint64_t));
    std::uint64_t id;
    std::array<std::byte, Bytes - sizeof(id)> body;

    explicit Payload(std::uint64_t id_) noexcept
        : id(id_) {
        body.fill(static_cast<std::byte>(id & 255U));
    }

    bool valid() const noexcept {
        const auto expected = static_cast<std::byte>(id & 255U);
        for (const auto value : body) {
            if (value != expected)
                return false;
        }
        return true;
    }
};

/// Multiplication by an odd number permutes a power-of-two array without collisions.
template <std::size_t Capacity>
struct StridedMapper {
    std::size_t map(std::size_t index) const noexcept { return (index * 17) & (Capacity - 1); }
};

/// A fixed-storage index queue baseline; SCQ guarantees it cannot overflow.
template <std::size_t Capacity>
class MutexIndexQueue {
public:
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    void Push(std::size_t index) {
        const std::lock_guard guard(mutex);
        if (count == Capacity)
            std::abort();
        entries.at(tail) = index;
        tail = (tail + 1) % Capacity;
        ++count;
    }

    std::size_t Pop() {
        const std::lock_guard guard(mutex);
        if (count == 0)
            return npos;
        const auto index = entries.at(head);
        head = (head + 1) % Capacity;
        --count;
        return index;
    }

private:
    std::mutex mutex;
    std::array<std::size_t, Capacity> entries{};
    std::size_t head = 0;
    std::size_t tail = 0;
    std::size_t count = 0;
};

struct Cas {
    static constexpr std::string_view NAME = "cas";
    template <class T, std::size_t Capacity>
    using Queue = containers::sync::SCQ<T, Capacity>;
};

struct ScqIndex {
    static constexpr std::string_view NAME = "scq-index";
    template <class T, std::size_t Capacity>
    using Queue = containers::sync::SCQ<T, Capacity, IdentIndexMapper<std::size_t>, containers::sync::SCQIndexRingBuffer<Capacity>>;
};

struct CasBlockInterleavedMapper {
    static constexpr std::string_view NAME = "cas-block-interleaved-mapper-64";
    static constexpr std::size_t BLOCK = 64;
    template <class T, std::size_t Capacity>
    using Queue = containers::sync::SCQ<
        T,
        Capacity,
        BlockInterleavedMapper<Capacity, BLOCK>,
        containers::sync::CasIndexRingBuffer<Capacity, std::size_t, BlockInterleavedMapper<Capacity, BLOCK>>>;
};

struct CasBitReversedMapper {
    static constexpr std::string_view NAME = "cas-bit-reversed-mapper-64";
    static constexpr std::size_t BLOCK = 64;
    template <class T, std::size_t Capacity>
    using Queue = containers::sync::SCQ<
        T,
        Capacity,
        BitReversedMapper<Capacity, BLOCK>,
        containers::sync::CasIndexRingBuffer<Capacity, std::size_t, BitReversedMapper<Capacity, BLOCK>>>;
};

struct MutexIndex {
    static constexpr std::string_view NAME = "mutex-index";
    template <class T, std::size_t Capacity>
    using Queue = containers::sync::SCQ<T, Capacity, IdentIndexMapper<std::size_t>, MutexIndexQueue<Capacity>>;
};

} // namespace doppio::bench
