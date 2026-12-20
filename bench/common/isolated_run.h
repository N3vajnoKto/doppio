#pragma once

#include "bench/common/queue_benchmark.h"

#include <array>
#include <cerrno>
#include <functional>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#endif

namespace doppio::bench {

struct IsolatedResult {
    QueueMeasurement measurement;
    std::string error;
};

/// Use a fresh process for each trial so RSS high-water marks do not carry over between queues.
/// The parent also bounds calls that spin inside a broken queue implementation.
inline IsolatedResult runIsolated(const std::function<QueueMeasurement()>& measure, std::size_t timeout_ms) {
#if defined(__unix__) || defined(__APPLE__)
    struct WireResult {
        QueueMeasurement measurement{};
        std::array<char, 192> error{};
    };

    // POSIX guarantees at least 512 bytes of pipe capacity; the child must never wait for a reader.
    static_assert(std::is_trivially_copyable_v<WireResult> && sizeof(WireResult) <= 512);
    std::array<int, 2> descriptors{};
    if (pipe(descriptors.data()) != 0)
        throw std::system_error(errno, std::generic_category(), "pipe failed");
    const auto child = fork();
    if (child < 0) {
        close(descriptors.front());
        close(descriptors.back());
        throw std::runtime_error("fork failed");
    }
    if (child == 0) {
        close(descriptors.front());
        WireResult result;
        try {
            result.measurement = measure();
        } catch (const std::exception& error) {
            auto message = std::string_view(error.what());
            if (message.empty())
                message = "Benchmark worker threw an exception with no message";
            std::copy_n(message.begin(), std::min(message.size(), result.error.size() - 1), result.error.begin());
        } catch (...) {
            constexpr std::string_view MESSAGE = "Unknown exception in benchmark worker";
            std::copy(MESSAGE.begin(), MESSAGE.end(), result.error.begin());
        }
        const auto* bytes = reinterpret_cast<const char*>(&result);
        std::size_t sent = 0;
        while (sent < sizeof(result)) {
            const auto count = write(descriptors.back(), bytes + sent, sizeof(result) - sent);
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
                _exit(2);
            sent += static_cast<std::size_t>(count);
        }
        close(descriptors.back());
        _exit(result.error.front() == '\0' ? 0 : 1);
    }
    close(descriptors.back());
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    int status = 0;
    while (true) {
        const auto waited = waitpid(child, &status, WNOHANG);
        if (waited == child)
            break;
        if (waited < 0) {
            if (errno == EINTR)
                continue;
            close(descriptors.front());
            throw std::runtime_error("waitpid failed");
        }
        if (Clock::now() >= deadline) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
            close(descriptors.front());
            return {.measurement = {}, .error = "timeout"};
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    WireResult result;
    auto* bytes = reinterpret_cast<char*>(&result);
    std::size_t received = 0;
    while (received < sizeof(result)) {
        const auto count = read(descriptors.front(), bytes + received, sizeof(result) - received);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        received += static_cast<std::size_t>(count);
    }
    close(descriptors.front());
    if (WIFSIGNALED(status))
        return {.measurement = {}, .error = "worker signal " + std::to_string(WTERMSIG(status))};
    if (received != sizeof(result))
        return {.measurement = {}, .error = "incomplete worker result"};
    return {.measurement = result.measurement, .error = std::string(result.error.data())};
#else
    throw std::runtime_error("Isolated queue benchmarks require a POSIX platform (Linux/macOS)");
#endif
}

} // namespace doppio::bench
