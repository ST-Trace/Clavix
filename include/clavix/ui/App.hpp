#pragma once

#include <memory>

namespace Clavix::Protocol {
class Endpoint;
}

namespace Clavix::Ui {

/// The front-end shell.
///
/// It owns the terminal and the event loop, and it speaks to the editor in exactly
/// two verbs: send an operation, paint a frame. It holds no editor state, runs no
/// coroutine and never blocks on I/O that the back-end should own, so the same
/// class works whether the back-end is a thread in this process or a server on the
/// other end of a pipe.
class App {
public:
    explicit App(Protocol::Endpoint& endpoint);
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    /// Blocks until the back-end closes the endpoint or the terminal goes away.
    /// Returns false when there is no usable console to take over.
    auto Run() -> bool;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace Clavix::Ui
