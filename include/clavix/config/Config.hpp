#pragma once

#include <asio.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Clavix::Config {

struct EditorOptions {
    std::string theme{"clavix-dark"};
    std::int32_t tabWidth{4};
    bool lineNumbers{true};
    bool relativeNumbers{false};
};

struct RuntimeOptions {
    /// 0 means "derive from the CPU count".
    std::int32_t workerThreads{0};
    bool logToFile{true};
};

struct LspOptions {
    bool enabled{false};
    std::string command{"clangd"};
    std::vector<std::string> arguments{"--background-index"};
};

struct ScriptOptions {
    bool enabled{false};
    std::string defaultEngine{"lua"};
    std::vector<std::string> modulePaths{};
    /// Directory scanned for .wasm operation modules.
    std::string wasmModuleDir{"plugins"};
};

/// On-disk configuration, serialised with glaze.
struct Document {
    std::string name{"default"};
    EditorOptions editor;
    RuntimeOptions runtime;
    LspOptions lsp;
    ScriptOptions script;
};

[[nodiscard]] auto DefaultConfig() -> Document;

/// @param error filled in when the JSON cannot be read.
[[nodiscard]] auto ParseJson(std::string_view json, std::string& error) -> std::optional<Document>;

[[nodiscard]] auto SerializeJson(const Document& value) -> std::string;

/// Read a config file through asio; a missing file yields the defaults.
[[nodiscard]] auto Load(const std::filesystem::path& path) -> asio::awaitable<Document>;

/// Blocking read, for the startup path: the worker count has to be known before
/// the io_context exists, so this cannot use the coroutine version.
[[nodiscard]] auto LoadSync(const std::filesystem::path& path) -> Document;

auto Save(const std::filesystem::path& path, const Document& value) -> asio::awaitable<void>;

} // namespace Clavix::Config
