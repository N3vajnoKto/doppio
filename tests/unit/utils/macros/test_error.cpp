#include <gtest/gtest.h>
#include <type.h>
#include <utils/macros/error.h>

#include <type_traits>

// Generated types have external linkage and int-sized storage, and preserve caller-supplied variant names.
// NOLINTBEGIN(misc-use-internal-linkage,performance-enum-size,readability-identifier-naming)
CREATE_ERROR((doppio, test, errors), RingBufferError, (empty), (full, "Ring buffer is full"), (invalid, ), )
CREATE_ERROR((other), BufferError, (empty))
CREATE_ERROR((), GlobalError, (failure))
// NOLINTEND(misc-use-internal-linkage,performance-enum-size,readability-identifier-naming)

TEST(Error, MemberMessages) {
    using doppio::test::errors::RingBufferError;
    constexpr auto empty = RingBufferError::empty;
    static_assert(std::is_same_v<std::remove_cv_t<decltype(empty)>, RingBufferError>);
    static_assert(empty.message() == "empty");
    static_assert(noexcept(empty.message()));
    EXPECT_EQ(empty.message(), "empty");
    EXPECT_EQ(RingBufferError::full.message(), "Ring buffer is full");
    EXPECT_EQ(RingBufferError::invalid.message(), "invalid");
    EXPECT_EQ(other::BufferError::empty.message(), "empty");
    EXPECT_EQ(GlobalError::failure.message(), "failure");
}

TEST(Error, ValueSemantics) {
    using doppio::test::errors::RingBufferError;
    static_assert(sizeof(RingBufferError) == sizeof(int));
    static_assert(std::is_trivially_copyable_v<RingBufferError>);
    static_assert(!std::is_convertible_v<int, RingBufferError>);
    static_assert(!std::is_convertible_v<RingBufferError, int>);
    static_assert(!std::is_convertible_v<other::BufferError, RingBufferError>);
    static_assert(RingBufferError::empty != RingBufferError::full);
    auto error = RingBufferError::empty;
    EXPECT_EQ(error, RingBufferError::empty);
    error = RingBufferError::full;
    EXPECT_EQ(error, RingBufferError::full);
    EXPECT_NE(error, RingBufferError::empty);
    EXPECT_EQ(static_cast<RingBufferError>(static_cast<int>(error)), error);
    EXPECT_EQ(static_cast<RingBufferError>(0).message(), "Unknown error");
    EXPECT_EQ(static_cast<RingBufferError>(999).message(), "Unknown error");
}

TEST(Error, ExpectedMemberMessage) {
    using doppio::test::errors::RingBufferError;
    constexpr doppio::Expected<int, RingBufferError> result = doppio::Unexpected(RingBufferError::full);
    static_assert(result.error().message() == "Ring buffer is full");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), RingBufferError::full);
    EXPECT_EQ(result.error().message(), "Ring buffer is full");
}
