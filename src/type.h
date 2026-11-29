#pragma once

#include <expected>
#include <system_error>

namespace doppio {

template <class T>
using Expected = std::expected<T, std::error_code>;

class Unexpected : public std::unexpected<std::error_code> {
public:
    explicit Unexpected(std::error_code ec)
        : std::unexpected<std::error_code>(ec) {}

    template <class T>
    explicit Unexpected(T value)
        : std::unexpected<std::error_code>(make_error_code(value)) {}
};

} // namespace doppio
