#pragma once

#include "containers/sync/index_queue.h"
#include "type.h"
#include "utils/index_mapper.h"
#include "utils/macros/error.h"

#include <array>
#include <cstddef>
#include <memory>
#include <ranges>
#include <type_traits>
#include <utility>

CREATE_ERROR((doppio, containers, sync), SCQError, (SCQIsEmpty, "SCQ is empty"), (SCQIsFull, "SCQ is full"), )

namespace doppio::containers::sync {

template <class T>
using Expected = doppio::Expected<T, SCQError>;

template <class T, size_t Size, class Mapper = IdentIndexMapper<size_t>, class IndexQueue = CasIndexRingBuffer<Size, size_t>>
    requires (Size > 0 && (Size & (Size - 1)) == 0 && std::is_nothrow_move_constructible_v<T> && std::is_nothrow_copy_constructible_v<T>)
class SCQ {
public:
    SCQ() {
        Mapper mp;
        for (auto i : std::views::iota(size_t{0}, Size)) {
            fq.Push(mp.map(i));
        }
    }

    // All producers and consumers must have stopped before destruction.
    ~SCQ() {
        for (auto i = aq.Pop(); i != IndexQueue::npos; i = aq.Pop()) {
            std::destroy_at(std::launder(elementAt(i)));
        }
    }

    template <class U>
        requires (std::is_nothrow_constructible_v<T, U&&>)
    Expected<void> Push(U&& entry) {
        auto i = fq.Pop();
        if (i == IndexQueue::npos) {
            return Unexpected(SCQError::SCQIsFull);
        }
        std::construct_at(elementAt(i), std::forward<U>(entry));
        aq.Push(i);
        return {};
    }

    Expected<T> Pop() {
        auto i = aq.Pop();
        if (i == IndexQueue::npos) {
            return Unexpected(SCQError::SCQIsEmpty);
        }
        auto* entry = std::launder(elementAt(i));
        auto res = std::move(*entry);
        std::destroy_at(entry);
        fq.Push(i);
        return res;
    }

private:
    T* elementAt(size_t index) noexcept { return reinterpret_cast<T*>(data.data() + (index * sizeof(T))); }

    IndexQueue fq;
    IndexQueue aq;
    alignas(T) std::array<std::byte, Size * sizeof(T)> data;
};

} // namespace doppio::containers::sync
