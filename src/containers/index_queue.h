// Index queues are MCMP queues for indexes
// There are some special conditions for such queues
// - It cannot be overflowed by usage
// - There no such situation that two concurent threads try push same value
// - Values are in [0, Size) segment

#pragma once

#include "utils/consteval.h"
#include "utils/index_mapper.h"

#include <array>
#include <atomic>
#include <type_traits>

namespace doppio::containers::sync {

template <std::size_t Size, class I = std::size_t, class IndexMapper = IdentIndexMapper<I>>
    requires ((Size & (Size - 1)) == 0 && std::is_integral_v<I> && Log2(Size) < (sizeof(I) * 8) / 2)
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
            I entry = EmplaceCycle(npos, Cycle(t));
            std::atomic_ref<I> entry_ref(data[pos]);
            if (entry_ref.compare_exchange_weak(entry, value)) {
                tail.compare_exchange_weak(t, t + 1);
                return;
            }
            if (entry != npos) {
                if (tail.compare_exchange_weak(t, t + 1)) {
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

            if (CompareCycle(Cycle(entry), Cycle(h)) != 1 &&
                entry_ref.compare_exchange_strong(entry, EmplaceCycle(npos, Cycle(h) + 1))) {
                head.compare_exchange_weak(h, h + 1);
                return Value(entry);
            }
            if (head.compare_exchange_weak(h, h + 1)) {
                ++h;
            }
        }
    }

    static I Cycle(I point) noexcept {
        // Truncate before shifting right so integer promotion cannot preserve the empty bit.
        return static_cast<I>(point << 1) >> (size_log + 1);
    }

    static I Value(I point) noexcept {
        return point & ((I(1) << size_log) - 1);
    }

    static I EmplaceCycle(I value, I cycle) noexcept {
        return (value & inverse_cycle_mask) | (static_cast<I>(cycle << (size_log + 1)) >> 1);
    }

    static int CompareCycle(I a, I b) noexcept {
        auto diff = (a - b) & (cycle_range - 1);
        return ((a > b) - (a < b)) * (diff > (cycle_range >> 1) ? -1 : 1);
    }

private:
    static constexpr I size_log = Log2(Size);
    static constexpr I cycle_range = (I(1) << (sizeof(I) * 8 - size_log));
    static constexpr I inverse_cycle_mask = ((I(1) << size_log) - 1) | (I(1) << (sizeof(I) * 8 - 1));

    std::atomic<I> head = 0;
    std::atomic<I> tail = 0;
    std::array<I, Size> data;
};

} // namespace doppio::containers::sync
