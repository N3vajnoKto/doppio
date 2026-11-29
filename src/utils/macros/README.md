# Errors

Include `<utils/macros/error.h>` and invoke `CREATE_ERROR` at global scope:

```cpp
CREATE_ERROR(
    (doppio, containers),
    RingBufferError,
    (empty),
    (full, "Ring buffer is full"),
)

auto error = doppio::containers::RingBufferError::full;
auto text = error.message(); // "Ring buffer is full"
auto same_text = doppio::containers::RingBufferError::full.message();
```

The macro declares a class containing an enum value. C++ enums cannot have member
functions or serve as base classes. The wrapper provides a `constexpr`, `noexcept`
`message() const` method returning `std::string_view`. Named constants have the
wrapper type, so `auto` preserves access to the method. Values support copying,
assignment, and equality comparisons without implicit integer conversions.

Namespace components are comma-separated; `()`
selects the global namespace. At least one variant is required, and a trailing
comma is supported. Variants accept `(name)` or `(name, message)`; an omitted
or empty message defaults to the variant identifier. Values start at 1. An
unrecognized value, such as `static_cast<RingBufferError>(999)`, returns
`"Unknown error"`. Use `static_cast<int>(error)` to obtain the numeric value.
The type is a class rather than a language enum: `switch` requires explicit
integer casts for both the condition and case labels. No default constructor or
ordering operators are generated. Variant names must not conflict with generated
members (`Code`, `code`, `message`) or the class name.

The header requires C++20 or newer. Definitions are inline and may be shared by
multiple translation units. Declare each error type once per translation unit.
`doppio::Expected<T, E>` accepts the wrapper as its error type, and
`doppio::Unexpected(error)` constructs an unexpected value of that type:

```cpp
doppio::Expected<int, doppio::containers::RingBufferError> result =
    doppio::Unexpected(doppio::containers::RingBufferError::full);
auto text = result.error().message(); // "Ring buffer is full"
```
