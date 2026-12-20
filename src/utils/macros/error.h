#pragma once

#include <string_view>

// Token manipulation and declaration generation require preprocessor macros.
// NOLINTBEGIN(cppcoreguidelines-macro-usage)

// Invoke at global scope. Variants are (name) or (name, message).
#define DOPPIO_EC_UNPACK(...) __VA_ARGS__
#define DOPPIO_EC_FIRST(a, ...) a
#define DOPPIO_EC_STRING_I(...) #__VA_ARGS__
#define DOPPIO_EC_STRING(...) DOPPIO_EC_STRING_I(__VA_ARGS__)

// Deferred expansion supports variable-length lists and a trailing comma.
#define DOPPIO_EC_EXPAND1(...) __VA_ARGS__
#define DOPPIO_EC_EXPAND2(...) DOPPIO_EC_EXPAND1(DOPPIO_EC_EXPAND1(DOPPIO_EC_EXPAND1(__VA_ARGS__)))
#define DOPPIO_EC_EXPAND3(...) DOPPIO_EC_EXPAND2(DOPPIO_EC_EXPAND2(DOPPIO_EC_EXPAND2(__VA_ARGS__)))
#define DOPPIO_EC_EXPAND(...) DOPPIO_EC_EXPAND3(DOPPIO_EC_EXPAND3(DOPPIO_EC_EXPAND3(__VA_ARGS__)))
#define DOPPIO_EC_PARENS ()
#define DOPPIO_EC_EACH(m, d, ...) __VA_OPT__(DOPPIO_EC_EXPAND(DOPPIO_EC_EACH_I(m, d, __VA_ARGS__)))
#define DOPPIO_EC_EACH_I(m, d, a, ...) m(d, a) __VA_OPT__(DOPPIO_EC_AGAIN DOPPIO_EC_PARENS(m, d, __VA_ARGS__))
#define DOPPIO_EC_AGAIN() DOPPIO_EC_EACH_I

#define DOPPIO_EC_NS_OPEN(d, n) namespace n {
#define DOPPIO_EC_NS_CLOSE(d, n) }
#define DOPPIO_EC_ENUM(d, item) DOPPIO_EC_FIRST item,
#define DOPPIO_EC_ENUMS(first, ...) DOPPIO_EC_FIRST first = 1, DOPPIO_EC_EACH(DOPPIO_EC_ENUM, _, __VA_ARGS__)
#define DOPPIO_EC_CONSTANT(type, item) static const type DOPPIO_EC_FIRST item;
// The class must be complete before defining constants of its own type.
#define DOPPIO_EC_CONSTANT_DEF(type, item) inline constexpr type type::DOPPIO_EC_FIRST item{type::Code::DOPPIO_EC_FIRST item};
#define DOPPIO_EC_MESSAGE(d, item) DOPPIO_EC_MESSAGE_I item
#define DOPPIO_EC_MESSAGE_I(name, ...) DOPPIO_EC_MESSAGE_II(name, __VA_ARGS__, , )
#define DOPPIO_EC_MESSAGE_II(name, message, ...)                                                                                           \
    case Code::name:                                                                                                                       \
        return DOPPIO_EC_TEXT(name, message);
#define DOPPIO_EC_TEXT(name, ...) DOPPIO_EC_TEXT_I(name __VA_OPT__(, __VA_ARGS__), DOPPIO_EC_STRING(name))
#define DOPPIO_EC_TEXT_I(name, text, ...) text
#define CREATE_ERROR(path, type, ...)                                                                                                      \
    DOPPIO_EC_EACH(DOPPIO_EC_NS_OPEN, _, DOPPIO_EC_UNPACK path)                                                                            \
    class type {                                                                                                                           \
        enum class Code : int {                                                                                                            \
            DOPPIO_EC_ENUMS(__VA_ARGS__)                                                                                                   \
        };                                                                                                                                 \
        explicit constexpr type(Code code_) noexcept                                                                                       \
            : code(code_) {}                                                                                                               \
                                                                                                                                           \
    public:                                                                                                                                \
        explicit constexpr type(int code_) noexcept                                                                                        \
            : type(static_cast<Code>(code_)) {}                                                                                            \
        [[nodiscard]] constexpr std::string_view message() const noexcept {                                                                \
            switch (code) { DOPPIO_EC_EACH(DOPPIO_EC_MESSAGE, _, __VA_ARGS__) default : return "Unknown error"; }                          \
        }                                                                                                                                  \
        explicit constexpr operator int() const noexcept { return static_cast<int>(code); }                                                \
        constexpr bool operator==(const type&) const noexcept = default;                                                                   \
        DOPPIO_EC_EACH(DOPPIO_EC_CONSTANT, type, __VA_ARGS__)                                                                              \
                                                                                                                                           \
    private:                                                                                                                               \
        Code code;                                                                                                                         \
    };                                                                                                                                     \
    DOPPIO_EC_EACH(DOPPIO_EC_CONSTANT_DEF, type, __VA_ARGS__)                                                                              \
    DOPPIO_EC_EACH(DOPPIO_EC_NS_CLOSE, _, DOPPIO_EC_UNPACK path)

// NOLINTEND(cppcoreguidelines-macro-usage)
