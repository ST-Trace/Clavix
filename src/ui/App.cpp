#include "clavix/ui/App.hpp"

#include "clavix/protocol/Endpoint.hpp"
#include "clavix/protocol/Operation.hpp"
#include "clavix/ui/Terminal.hpp"

#include <chrono>
#include <cstdint>
#include <utility>
#include <vector>

namespace Clavix::Ui {

namespace {

/// How long the front-end blocks before re-checking the endpoint. Short enough
/// that a dead back-end is noticed promptly, long enough to stay idle in a
/// real terminal.
constexpr auto kWaitSlice = std::chrono::milliseconds(100);

} // namespace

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

    /// Paint one frame, handling a back-end replacement: a different epoch
    /// means everything on screen belongs to a dead session, so drop this
    /// delta, report the viewport again and ask for a full frame.
    void Paint(const Protocol::Frame& frame) {
        if (_epoch == 0) {
            _epoch = frame.epoch;
        } else if (frame.epoch != _epoch) {
            _epoch = frame.epoch;
            _reportedSize = {};
            ReportViewport();
            if (!frame.full) {
                _endpoint.Send(
                    Protocol::Operation::MakeSimple(Protocol::OperationKind::RequestFull));
                return;
            }
        }
        _terminal.Present(frame);
    }

    Protocol::Endpoint& _endpoint;
    Terminal _terminal;
    Surface::Size _reportedSize{};
    std::uint64_t _epoch{0};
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
            impl.Paint(*frame);
        }

        if (impl._endpoint.IsClosed()) {
            break;
        }

        const auto activity = impl._terminal.WaitForActivity(kWaitSlice);
        if (activity != Terminal::Activity::Input) {
            // A frame arrived, or the slice elapsed: loop round, repaint and
            // re-check whether the back-end went away.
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
        impl.Paint(*frame);
    }

    impl._terminal.Close();
    return true;
}

} // namespace Clavix::Ui
