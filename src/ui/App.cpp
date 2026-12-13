#include "clavix/ui/App.hpp"

#include "clavix/protocol/Endpoint.hpp"
#include "clavix/protocol/Operation.hpp"
#include "clavix/ui/Terminal.hpp"

#include <cstdint>
#include <utility>
#include <vector>

namespace Clavix::Ui {

struct App::Impl {
    explicit Impl(Protocol::Endpoint& endpoint)
        : _endpoint(endpoint) {}

    /// Tell the back-end how big the screen is. The back-end owns layout and
    /// cannot guess, so this is the only thing the front-end knows that it does
    /// not.
    void ReportViewport() {
        const auto size = _terminal.GetSize();
        if (size == _reportedSize) {
            return;
        }
        _reportedSize = size;
        _endpoint.Send(Protocol::Operation::MakeResize(
            static_cast<std::uint16_t>(size.rows), static_cast<std::uint16_t>(size.columns),
            _terminal.ColorDepth()));
    }

    Protocol::Endpoint& _endpoint;
    Terminal _terminal;
    Surface::Size _reportedSize{};
};

App::App(Protocol::Endpoint& endpoint)
    : _impl(std::make_unique<Impl>(endpoint)) {}

App::~App() = default;

auto App::Run() -> bool {
    auto& impl = *_impl;

    if (!impl._terminal.Open()) {
        return false;
    }

    // The back-end publishes from its own thread; the terminal owns the Win32
    // event that wakes this loop.
    impl._endpoint.SetFrameReadyHandler([&impl] { impl._terminal.NotifyFrameReady(); });

    impl.ReportViewport();

    for (;;) {
        // Paint everything the back-end has produced. A burst of frames collapses
        // to the newest one, which keeps input latency bounded.
        while (const auto frame = impl._endpoint.TakeFrame()) {
            impl._terminal.Present(*frame);
        }

        if (impl._endpoint.IsClosed()) {
            break;
        }

        if (!impl._terminal.WaitForActivity()) {
            // Only a frame arrived; loop round and paint it.
            continue;
        }

        bool resized = false;
        auto events = impl._terminal.ReadInput(resized);

        if (resized) {
            impl.ReportViewport();
        }

        for (auto& event : events) {
            if (!impl._endpoint.Send(Protocol::Operation::MakeInput(std::move(event)))) {
                break;
            }
        }
    }

    // Paint the final frame the back-end published just before it quit.
    while (const auto frame = impl._endpoint.TakeFrame()) {
        impl._terminal.Present(*frame);
    }

    impl._terminal.Close();
    return true;
}

} // namespace Clavix::Ui
