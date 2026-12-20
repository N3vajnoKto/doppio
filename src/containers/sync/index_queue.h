// Index queues are MCMP queues for indexes
// There are some special conditions for such queues
// - It cannot be overflowed by usage
// - There no such situation that two concurent threads try push same value
// - Values are in [0, Size) segment

#pragma once

#include "utils/arithmetic.h"
#include "utils/consteval.h"
#include "utils/index_mapper.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace doppio::containers::sync {

template <std::size_t Size, class I = std::size_t, class IndexMapper = IdentIndexMapper<I>>
    requires (Size > 0 && (Size & (Size - 1)) == 0 && std::is_integral_v<I> && Log2(Size) < (sizeof(I) * 8) / 2)
class CasIndexRingBuffer {
public:
    CasIndexRingBuffer()
        : head(0)
        , tail(0) {
        data.fill(EmplaceCycle(npos, I(0)));
    };

    static constexpr I npos = I(-1);

    // returns void and marked noexcept as it cannot be overflowed
    void Push(I index) noexcept {
        auto t = tail.load();
        while (true) {
            auto pos = IndexMapper().map(Value(t));
            auto value = EmplaceCycle(index, Cycle(t));
            const I empty = EmplaceCycle(npos, Cycle(t));
            I entry = empty;
            std::atomic_ref<I> entry_ref(data[pos]);
            if (entry_ref.compare_exchange_weak(entry, value)) {
                tail.compare_exchange_weak(t, t + 1);
                return;
            }
            if (entry != empty) {
                if (tail.compare_exchange_strong(t, t + 1)) {
                    ++t;
                }
            }
        }
    }

    // returns special value I(-1) if queue is empty
    I Pop() noexcept {
        auto h = head.load();
        while (true) {
            if (h == tail.load()) {
                return npos;
            }
            auto pos = IndexMapper().map(Value(h));
            std::atomic_ref<I> entry_ref(data[pos]);
            auto entry = entry_ref.load();

            if (CompareCycle(Cycle(entry), Cycle(h)) != 1 && entry_ref.compare_exchange_strong(entry, EmplaceCycle(npos, Cycle(h) + 1))) {
                head.compare_exchange_weak(h, h + 1);
                return Value(entry);
            }
            if (head.compare_exchange_strong(h, h + 1)) {
                ++h;
            }
        }
    }

private:
    static I Cycle(I point) noexcept {
        // Truncate before shifting right so integer promotion cannot preserve the empty bit.
        return static_cast<I>(point << 1) >> (size_log + 1);
    }

    static I Value(I point) noexcept { return point & ((I(1) << size_log) - 1); }

    static I EmplaceCycle(I value, I cycle) noexcept {
        return (value & inverse_cycle_mask) | (static_cast<I>(cycle << (size_log + 1)) >> 1);
    }

    static int CompareCycle(I a, I b) noexcept {
        const auto diff = a > b ? a - b : b - a;
        return ((a > b) - (a < b)) * (diff > (cycle_range >> 1) ? -1 : 1);
    }

    static constexpr I size_log = Log2(Size);
    // The highest bit marks an empty slot and is not part of the cycle.
    static constexpr I cycle_range = (I(1) << (sizeof(I) * 8 - size_log - 1));
    static constexpr I inverse_cycle_mask = ((I(1) << size_log) - 1) | (I(1) << (sizeof(I) * 8 - 1));

    std::atomic<I> head = 0;
    std::atomic<I> tail = 0;
    std::array<I, Size> data;
};

template <std::size_t Size, class I = std::size_t, class IndexMapper = IdentIndexMapper<I>>
    requires (
        Size > 0 && (Size & (Size - 1)) == 0
        && std::is_integral_v<I> && std::is_unsigned_v<I> && !std::is_same_v<I, bool> && Log2(Size) < (sizeof(I) * 8) / 2
    )
class SCQIndexRingBuffer {
public:
    SCQIndexRingBuffer()
        : head(Size * 2)
        , tail(Size * 2)
        , threshold(-1) {
        data.fill(MakeEntry(0, true, npos));
    };

    static constexpr I npos = I((Size * 2) - 1);
    static constexpr I threshold_max = I((Size * 3) - 1);

    // returns void and marked noexcept as it cannot be overflowed
    void Push(I index) noexcept {
        while (true) {
            auto t = tail.fetch_add(I(1));
            auto tc = PositionCycle(t);
            std::atomic_ref entry(data[IndexMapper().map(t & value_mask)]);
            auto entry_val = entry.load();
            if (CompareCycle(Cycle(entry_val), tc) == -1 && Value(entry_val) == npos) {
                if (!IsSafe(entry_val)) {
                    if (ModularCompare(head.load(), t) > 0) {
                        continue;
                    }
                }
                auto new_entry = MakeEntry(tc, true, index);
                if (!entry.compare_exchange_strong(entry_val, new_entry)) {
                    continue;
                }

                if (threshold.load() != threshold_max) {
                    threshold.store(threshold_max);
                }
                return;
            }
        }
    }

    // returns npos if queue is empty
    I Pop() noexcept {
        if (threshold.load() < 0) {
            return npos;
        }

        while (true) {
            auto h = head.fetch_add(I(1));
            auto hc = PositionCycle(h);
            std::atomic_ref entry(data[IndexMapper().map(h & value_mask)]);
            while (true) {
                auto entry_val = entry.load();
                if (CompareCycle(Cycle(entry_val), hc) == 0) {
                    entry.fetch_or(npos);
                    return Value(entry_val);
                }

                auto new_entry = MakeEntry(Cycle(entry_val), false, Value(entry_val));
                if (Value(entry_val) == npos) {
                    new_entry = MakeEntry(hc, IsSafe(entry_val), npos);
                }

                if (CompareCycle(Cycle(entry_val), hc) == -1) {
                    if (!entry.compare_exchange_weak(entry_val, new_entry)) {
                        continue;
                    }
                }
                break;
            }

            auto t = tail.load();
            const I next_h = static_cast<I>(h + 1);
            if (ModularCompare(next_h, t) >= 0) {
                Catchup(next_h, t);
                threshold.fetch_sub(1);
                return npos;
            }

            if (threshold.fetch_sub(1) <= 0) {
                return npos;
            }
        }
    }

private:
    static I PositionCycle(I position) noexcept {
        // The high bit is not stored in an entry's cycle; truncate before shifting back.
        return static_cast<I>(position << 1) >> (size_log + 1);
    }

    void Catchup(I h, I t) noexcept {
        while (!tail.compare_exchange_weak(t, h)) {
            t = tail.load();
            h = head.load();
            if (ModularCompare(h, t) <= 0) {
                return;
            }
        }
    }

    static I MakeEntry(I cycle, bool is_safe, I entry) noexcept { return entry | (I(is_safe) << size_log) | (cycle << (size_log + 1)); }

    static I Cycle(I entry) noexcept { return entry >> (size_log + 1); }

    static I Value(I entry) noexcept { return entry & value_mask; }

    static bool IsSafe(I entry) { return (entry & (I(1) << size_log)) != 0; }

    static int CompareCycle(I a, I b) noexcept {
        const auto diff = a > b ? a - b : b - a;
        return ((a > b) - (a < b)) * (diff > (cycle_range >> 1) ? -1 : 1);
    }

    static constexpr I size_log = Log2(Size) + 1;
    // The highest bit marks an empty slot and is not part of the cycle.
    static constexpr I cycle_range = (I(1) << (sizeof(I) * 8 - size_log - 1));
    static constexpr I value_mask = (I(1) << size_log) - 1;

    std::atomic<I> head = 0;
    std::atomic<I> tail = 0;
    std::atomic<int64_t> threshold;
    std::array<I, 2 * Size> data;
};

} // namespace doppio::containers::sync
