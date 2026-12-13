#include "clavix/script/Control.hpp"

#include <format>
#include <utility>

namespace Clavix::Script {

Control::Control(Ops::OpRegistry& registry)
    : _registry(registry),
      _engines(ProbeEngines()) {}

auto Control::Bindings() const -> std::vector<std::string> {
    std::vector<std::string> names;
    const auto& descriptors = _registry.Descriptors();
    names.reserve(descriptors.size());
    for (const auto& descriptor : descriptors) {
        names.push_back(descriptor.name);
    }
    return names;
}

auto Control::Eval(std::string_view source, std::string_view chunk) -> EvalResult {
    (void)source;

    return EvalResult{
        .ok = false,
        .value = {},
        .error = std::format("E: no scripting engine implementation is linked yet (chunk '{}'); "
                             "the operation table and the control layer are ready, the "
                             "interpreters are not",
                             chunk)};
}

auto Control::Summary() const -> std::string {
    std::string summary;
    for (const auto& engine : _engines) {
        if (!engine.available) {
            continue;
        }
        if (!summary.empty()) {
            summary += ' ';
        }
        summary += engine.name;
    }
    return summary;
}

} // namespace Clavix::Script
