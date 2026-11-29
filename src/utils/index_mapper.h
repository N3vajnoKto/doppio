#pragma once

#include <cstddef>

namespace doppio {

template <class I = std::size_t>
struct IdentIndexMapper {
    I map(const I& index) const {
        return index;
    }
};

} // namespace doppio
