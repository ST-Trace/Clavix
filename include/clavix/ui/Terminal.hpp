#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>

#include "clavix/core/View.hpp"
#include "clavix/protocol/Frame.hpp"
#include "clavix/surface/Canvas.hpp"

namespace Clavix::Ui {

/// The terminal, and nothing else.
///
/// It owns the console: raw mode, the alternate screen, window size, colour
/// depth, and turning a frame of cells into escape sequences. It knows nothing
/// about documents, modes or operations -- decoding a key press into
/// `Core::InputEvent` is the whole of its input vocabulary, and painting a
/// `Protocol::Frame` is the whole of its output vocabulary.
///
/// That is what makes the front-end replaceable: a GUI front-end implements the
/// same two verbs and needs no other change.
class Terminal {
public:
    Terminal();
    ~Terminal();

    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;

    /// Switch the console into raw mode on the alternate screen. Returns false
    /// when standard input is not a console (a redirected stdin has no layout).
    [[nodiscard]] auto Open() -> bool;
    void Close();

    [[nodiscard]] auto GetSize() const -> Surface::Size;
    /// Bits per channel the terminal can show; 24 when VT processing is on.
    [[nodiscard]] auto ColorDepth() const noexcept -> std::uint8_t;

    /// What woke the front-end loop.
    enum class Activity : std::uint8_t {
        /// A console record is waiting in the input buffer.
        Input,
        /// A frame has been published; paint it.
        Frame,
        /// Nothing happened before the timeout: re-check the endpoint, because
        /// the back-end may have died without closing anything.
        Idle,
    };

    /// Block until input arrives, a frame is ready, or `timeout` elapses.
    [[nodiscard]] auto WaitForActivity(std::chrono::milliseconds timeout) -> Activity;

    /// Wakes `WaitForActivity`. Called from the engine strand after `Publish`.
    void NotifyFrameReady();

    /// Drain every pending console record. `resized` reports a window size change,
    /// which the caller must forward as a Resize operation: the back-end owns
    /// layout and cannot guess the new size.
    auto ReadInput(bool& resized) -> std::vector<Core::InputEvent>;

    void Present(const Protocol::Frame& frame);

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace Clavix::Ui
