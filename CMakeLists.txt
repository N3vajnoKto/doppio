cmake_minimum_required(VERSION 3.30)

project(doppio LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DOPPIO_ENABLE_ASAN "Build the tests with AddressSanitizer" OFF)
option(DOPPIO_ENABLE_TSAN "Build the tests with ThreadSanitizer" OFF)
option(DOPPIO_BUILD_BENCHMARKS "Build the executables discovered under bench/" ON)

if(DOPPIO_ENABLE_ASAN AND DOPPIO_ENABLE_TSAN)
  message(FATAL_ERROR "Select either AddressSanitizer or ThreadSanitizer.")
endif()

find_package(Threads REQUIRED)
include(CTest)

if(BUILD_TESTING)
  include(FetchContent)
  FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.14.0
  )
  FetchContent_MakeAvailable(googletest)

  include(GoogleTest)
  file(GLOB_RECURSE tests_src CONFIGURE_DEPENDS tests/*.cpp)
  add_executable(tests ${tests_src})
  target_link_libraries(tests PRIVATE gtest_main gmock Threads::Threads)
  target_include_directories(tests PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}")

  if(DOPPIO_ENABLE_ASAN OR DOPPIO_ENABLE_TSAN)
    if(DOPPIO_ENABLE_ASAN)
      set(test_sanitizer address)
    else()
      set(test_sanitizer thread)
    endif()
    target_compile_options(tests PRIVATE "-fsanitize=${test_sanitizer}" -fno-omit-frame-pointer -g)
    target_link_options(tests PRIVATE "-fsanitize=${test_sanitizer}")
    set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)
  endif()

  gtest_discover_tests(tests NO_PRETTY_TYPES PROPERTIES TIMEOUT 30)
endif()

if(DOPPIO_BUILD_BENCHMARKS)
  include(cmake/Benchmarks.cmake)
  doppio_add_benchmarks("${PROJECT_SOURCE_DIR}/bench")
endif()
