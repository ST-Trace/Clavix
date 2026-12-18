#pragma once

#include <asio.hpp>

#include <cstddef>
#include <exception>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

namespace Clavix::Async {

/// Owns the single asio ::io_context that drives Clavix.
///
/// Threading model:
///   * the front-end runs on the main thread and never touches editor
///     state directly -- it only posts semantic input events here and receives
///     immutable view snapshots back;
///   * every mutation, coroutine and I/O operation runs on the worker pool,
///     serialised on one strand, so editor state needs no locks at all.
class Runtime {
public:
    using ExecutorType = asio::io_context::executor_type;
    using StrandType = asio::strand<ExecutorType>;

    /// @param workerCount 0 selects a sensible default from the CPU count.
    explicit Runtime(std::size_t workerCount = 0);
    ~Runtime();

    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    [[nodiscard]] static auto DefaultWorkerCount() noexcept -> std::size_t;

    [[nodiscard]] auto Context() noexcept -> asio::io_context& { return _context; }
    [[nodiscard]] auto Strand() noexcept -> StrandType& { return _strand; }
    [[nodiscard]] auto WorkerCount() const noexcept -> std::size_t { return _threads.size(); }

    /// Queue a callback on the engine strand.
    template <typename Fn>
    void Post(Fn&& fn) {
        asio::post(_strand, std::forward<Fn>(fn));
    }

    /// Fire-and-forget coroutine on the engine strand.
    ///
    /// A spawned coroutine must never be allowed to reach `std::terminate`: the
    /// completion handler catches the exception and hands it to `onError`
    /// (callers such as the back-end log it and close their endpoint). Without a
    /// handler the failure is swallowed rather than killing the process.
    template <typename T>
    void Spawn(asio::awaitable<T>&& operation,
               std::function<void(std::exception_ptr)> onError = {}) {
        asio::co_spawn(_strand, std::move(operation),
                       [handler = std::move(onError)](std::exception_ptr error) mutable {
                           if (!error) {
                               return;
                           }
                           if (handler) {
                               handler(error);
                           }
                       });
    }

    /// Run a coroutine on the strand and block until it finishes.
    ///
    /// Only safe to call from outside the pool (startup, or the UI thread):
    /// calling it from a worker thread deadlocks.
    template <typename T>
    auto AwaitSync(asio::awaitable<T>&& operation) -> T {
        return asio::co_spawn(_strand, std::move(operation), asio::use_future).get();
    }

    void AwaitSync(asio::awaitable<void>&& operation);

    /// Stop accepting work and join the worker threads. Idempotent.
    void Stop() noexcept;

private:
    asio::io_context _context;
    StrandType _strand;
    asio::executor_work_guard<ExecutorType> _workGuard;
    std::vector<std::thread> _threads;
};

} // namespace Clavix::Async
