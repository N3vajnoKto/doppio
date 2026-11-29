#pragma once

#include "containers/index_queue.h"
#include "type.h"
#include "utils/index_mapper.h"
#include "utils/macros/error_code.h"

#include <array>
#include <atomic>
#include <expected>
#include <ranges>
#include <system_error>
#include <type_traits>

CREATE_ERROR_CODE(
    (doppio, containers, sync),
    (SCQ, SCQError),
    (Ok),
    (SCQIsEmpty, "SCQ is empty"),
    (SCQIsFull, "SCQ is full"),
)

namespace doppio::containers::sync {

template <
    class T,
    size_t Size,
    class IndexMapper = IdentIndexMapper<size_t>,
    class IndexQueue = CasIndexRingBuffer<Size, size_t>>
    requires ((Size & (Size - 1)) == 0 && std::is_nothrow_move_constructible_v<T>)
class SCQ {
public:
    SCQ() noexcept {
        IndexMapper mapper;
        for (auto i : std::views::iota(size_t{0}, Size)) {
            fq.Push(mapper.map(i));
        }
    };

    template <class U>
    Expected<void> Push(U&& value) noexcept {
        auto index = fq.Pop();
        if (index == IndexQueue::npos) {
            return Unexpected(SCQError::SCQIsFull);
        }
        // constract at index
        aq.Push(index);
    }

    Expected<T> Pop() noexcept {
        auto index = aq.Pop();
        if (index == IndexQueue::npos) {
            return Unexpected(SCQError::SCQIsEmpty);
        }
        // getting element
        fq.Push(index);
    }

private:
    IndexQueue fq;
    IndexQueue aq;
    std::array<uint8_t, Size * sizeof(T)> data;
};

} // namespace doppio::containers::sync
