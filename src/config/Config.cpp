#include "clavix/config/Config.hpp"

#include "clavix/async/FileIO.hpp"

#include <glaze/glaze.hpp>

#include <fstream>
#include <iterator>
#include <system_error>

template <>
struct glz::meta<Clavix::Config::EditorOptions> {
    using T = Clavix::Config::EditorOptions;
    static constexpr auto value = glz::object("theme", &T::theme, "tab_width", &T::tabWidth,
                                              "line_numbers", &T::lineNumbers, "relative_numbers",
                                              &T::relativeNumbers);
};

template <>
struct glz::meta<Clavix::Config::RuntimeOptions> {
    using T = Clavix::Config::RuntimeOptions;
    static constexpr auto value = glz::object("worker_threads", &T::workerThreads, "log_to_file",
                                              &T::logToFile);
};

template <>
struct glz::meta<Clavix::Config::LspOptions> {
    using T = Clavix::Config::LspOptions;
    static constexpr auto value = glz::object("enabled", &T::enabled, "command", &T::command,
                                              "arguments", &T::arguments);
};

template <>
struct glz::meta<Clavix::Config::ScriptOptions> {
    using T = Clavix::Config::ScriptOptions;
    static constexpr auto value = glz::object("enabled", &T::enabled, "default_engine",
                                              &T::defaultEngine, "module_paths", &T::modulePaths,
                                              "wasm_module_dir", &T::wasmModuleDir);
};

template <>
struct glz::meta<Clavix::Config::Document> {
    using T = Clavix::Config::Document;
    static constexpr auto value = glz::object("name", &T::name, "editor", &T::editor, "runtime",
                                              &T::runtime, "lsp", &T::lsp, "script", &T::script);
};

namespace Clavix::Config {

auto DefaultConfig() -> Document {
    return Document{};
}

auto ParseJson(std::string_view json, std::string& error) -> std::optional<Document> {
    Document value{};

    constexpr auto settings = glz::opts{.error_on_unknown_keys = false};
    if (const auto status = glz::read<settings>(value, json); status.ec != glz::error_code::none) {
        error = glz::format_error(status, json);
        return std::nullopt;
    }

    return value;
}

auto SerializeJson(const Document& value) -> std::string {
    std::string output;
    constexpr auto settings = glz::opts{.prettify = true};
    static_cast<void>(glz::write<settings>(value, output));
    if (output.empty()) {
        output = "{}";
    }
    return output;
}

auto Load(const std::filesystem::path& path) -> asio::awaitable<Document> {
    std::error_code statusError;
    if (!std::filesystem::exists(path, statusError)) {
        co_return DefaultConfig();
    }

    std::string contents = co_await Async::ReadTextFile(path.string());

    std::string error;
    if (auto parsed = ParseJson(contents, error)) {
        co_return *parsed;
    }

    throw std::system_error{std::make_error_code(std::errc::invalid_argument),
                            "config " + path.string() + ": " + error};
}

auto Save(const std::filesystem::path& path, const Document& value) -> asio::awaitable<void> {
    co_await Async::WriteTextFile(path.string(), SerializeJson(value));
}

auto LoadSync(const std::filesystem::path& path) -> Document {
    std::error_code statusError;
    if (!std::filesystem::exists(path, statusError)) {
        return DefaultConfig();
    }

    std::ifstream file{path, std::ios::binary};
    if (!file) {
        throw std::system_error{std::make_error_code(std::errc::no_such_file_or_directory),
                                "config " + path.string()};
    }

    std::string contents{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};

    std::string error;
    if (auto parsed = ParseJson(contents, error)) {
        return *parsed;
    }

    throw std::system_error{std::make_error_code(std::errc::invalid_argument),
                            "config " + path.string() + ": " + error};
}

} // namespace Clavix::Config
