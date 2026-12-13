#pragma once

#include "clavix/ops/Registry.hpp"
#include "clavix/script/ScriptRuntime.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace Clavix::Script {

/// The scripting control layer.
///
/// It sits between the operation registry and whatever engines end up linked in.
/// Today no engine implements `ScriptRuntime::Eval`, so this class does the two
/// things that are already real: it reports which engines are compiled in, and it
/// publishes the operation table a script would be bound to. That table is the
/// contract the lua / js / py bindings will consume, so building it now is what
/// keeps the scripting layer from reshaping the operation layer later.
class Control {
public:
    explicit Control(Ops::OpRegistry& registry);

    /// Engines compiled into this binary, with their versions.
    [[nodiscard]] auto Engines() const noexcept -> const std::vector<EngineInfo>& {
        return _engines;
    }

    /// Operation names a script may call, in registration order.
    [[nodiscard]] auto Bindings() const -> std::vector<std::string>;

    /// Evaluate a chunk. No engine implementation is linked yet, so this reports
    /// that honestly instead of pretending to run.
    [[nodiscard]] auto Eval(std::string_view source, std::string_view chunk) -> EvalResult;

    /// One line for the status bar: `lua quickjs pocketpy wamr`.
    [[nodiscard]] auto Summary() const -> std::string;

private:
    Ops::OpRegistry& _registry;
    std::vector<EngineInfo> _engines;
};

} // namespace Clavix::Script
