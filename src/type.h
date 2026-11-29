#pragma once

#include "concepts.h"

#include <expected>

namespace doppio {

template <class T, Error E>
using Expected = std::expected<T, E>;

template <Error E>
using Unexpected = std::unexpected<E>;

} // namespace doppio
