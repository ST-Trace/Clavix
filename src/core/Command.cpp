#include "clavix/core/Command.hpp"

#include <format>

namespace Clavix::Core {

namespace {

auto Trim(std::string_view text) -> std::string_view {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

} // namespace

auto HelpText() -> std::string_view {
    return "i a I A o O insert | h j k l move | w b e words | 0 ^ $ line | gg G buffer | "
           "v V select, y d c act | x dd | p P paste | Ctrl-C copy | Ctrl-V paste | "
           ": command | Ctrl-S write | Ctrl-Q quit";
}

auto ParseCommand(std::string_view line) -> Command {
    auto body = Trim(line);
    if (!body.empty() && body.front() == ':') {
        body = Trim(body.substr(1));
    }
    if (body.empty()) {
        return {};
    }

    const auto split = body.find_first_of(" \t");
    const auto token = body.substr(0, split);
    const auto rest = (split == std::string_view::npos) ? std::string_view{} : Trim(body.substr(split));

    if (token == "q" || token == "quit") {
        return {.kind = CommandKind::Quit};
    }
    if (token == "q!") {
        return {.kind = CommandKind::ForceQuit};
    }
    if (token == "w" || token == "write" || token == "w!") {
        return {.kind = CommandKind::Write, .argument = std::string{rest}};
    }
    if (token == "wq" || token == "x" || token == "xit") {
        return {.kind = CommandKind::WriteQuit, .argument = std::string{rest}};
    }
    if (token == "wq!" || token == "x!") {
        return {.kind = CommandKind::WriteQuitForce, .argument = std::string{rest}};
    }
    if (token == "help" || token == "h") {
        return {.kind = CommandKind::Help};
    }
    if (token == "ops" || token == "operations") {
        return {.kind = CommandKind::Operations};
    }
    if (token == "op" || token == "call") {
        std::vector<std::string> arguments;
        auto remaining = rest;
        while (!remaining.empty()) {
            const auto end = remaining.find_first_of(" \t");
            arguments.emplace_back(remaining.substr(0, end));
            if (end == std::string_view::npos) {
                break;
            }
            remaining = Trim(remaining.substr(end));
        }
        if (arguments.empty()) {
            return {.error = "E471: Argument required: :op <name> [args...]"};
        }
        return {.kind = CommandKind::Operation,
                .argument = arguments.front(),
                .arguments = std::move(arguments)};
    }

    return {.error = std::format("E492: Not an editor command: {}", body)};
}

} // namespace Clavix::Core
