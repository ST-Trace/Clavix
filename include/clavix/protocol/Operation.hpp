#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "clavix/core/View.hpp"

namespace Clavix::Protocol {

/// Everything the front-end is allowed to ask the back-end for.
///
/// This is the whole command layer: a front-end produces one of these structs and
/// hands it over, and it never touches the editor state itself. The same structs
/// are the future wire format, which is why they stay plain data with no
/// pointers, no references and no behaviour beyond a few helpers.
enum class OperationKind : std::uint8_t {
    /// A decoded key event.
    Input,
    /// The terminal was resized, or the front-end learned its colour depth.
    Resize,
    /// Invoke a registered operation by name (`:op ...`, and later scripts).
    Execute,
    /// Step back one node in the operation tree.
    Undo,
    /// Step into the most recently used child node.
    Redo,
    /// The front-end lost its screen and asks for a full repaint.
    RequestFull,
    /// Leave the editor.
    Quit,
};

struct Operation {
    OperationKind kind{OperationKind::Input};
    /// Kind::Input only.
    Core::InputEvent input{};
    /// Kind::Resize only.
    std::uint16_t rows{0};
    std::uint16_t columns{0};
    /// Kind::Resize only: bits per channel, 24 for truecolor, 8 for 256 colours.
    std::uint8_t colorDepth{24};
    /// Kind::Execute only. An empty name asks the back-end to report the
    /// operation catalogue instead of invoking anything.
    std::string name{};
    std::vector<std::string> args{};

    [[nodiscard]] static auto MakeInput(Core::InputEvent event) -> Operation {
        Operation operation;
        operation.kind = OperationKind::Input;
        operation.input = std::move(event);
        return operation;
    }

    [[nodiscard]] static auto MakeResize(std::uint16_t rows, std::uint16_t columns,
                                         std::uint8_t colorDepth) -> Operation {
        Operation operation;
        operation.kind = OperationKind::Resize;
        operation.rows = rows;
        operation.columns = columns;
        operation.colorDepth = colorDepth;
        return operation;
    }

    [[nodiscard]] static auto MakeExecute(std::string name, std::vector<std::string> args)
        -> Operation {
        Operation operation;
        operation.kind = OperationKind::Execute;
        operation.name = std::move(name);
        operation.args = std::move(args);
        return operation;
    }

    [[nodiscard]] static auto MakeSimple(OperationKind kind) -> Operation {
        Operation operation;
        operation.kind = kind;
        return operation;
    }
};

} // namespace Clavix::Protocol
