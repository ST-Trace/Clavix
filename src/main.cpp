#include "clavix/Version.hpp"
#include "clavix/async/Runtime.hpp"
#include "clavix/config/Config.hpp"
#include "clavix/core/Session.hpp"
#include "clavix/ops/Registry.hpp"
#include "clavix/platform/Log.hpp"
#include "clavix/protocol/MemoryEndpoint.hpp"
#include "clavix/script/Control.hpp"
#include "clavix/script/ScriptRuntime.hpp"
#include "clavix/server/Server.hpp"
#include "clavix/surface/Canvas.hpp"
#include "clavix/ui/App.hpp"

#include <quill/Frontend.h>
#include <quill/LogMacros.h>

#include <cstddef>
#include <filesystem>
#include <format>
#include <print>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace Clavix;

struct CliOptions {
    std::filesystem::path file;
    std::filesystem::path config;
    bool showHelp{false};
    bool showVersion{false};
    bool showEngines{false};
    bool canvasDemo{false};
};

void PrintUsage() {
    std::println("usage: Clavix [options] [file]");
    std::println();
    std::println("options:");
    std::println("  -h, --help         show this help and exit");
    std::println("  -v, --version      show version information and exit");
    std::println("  -e, --engines      list embedded scripting engines and exit");
    std::println("      --canvas-demo  draw one frame into a canvas and dump it as ANSI");
    std::println("  -c, --config PATH  read settings from PATH (JSON)");
    std::println();
    std::println("tests: run clavix_tests (ctest --test-dir build -C Debug)");
}

auto ParseCli(int argc, char** argv) -> CliOptions {
    CliOptions options;

    for (int index = 1; index < argc; ++index) {
        const std::string_view argument{argv[index]};

        if (argument == "-h" || argument == "--help") {
            options.showHelp = true;
        } else if (argument == "-v" || argument == "--version") {
            options.showVersion = true;
        } else if (argument == "-e" || argument == "--engines") {
            options.showEngines = true;
        } else if (argument == "--canvas-demo") {
            options.canvasDemo = true;
        } else if (argument == "-c" || argument == "--config") {
            if (index + 1 >= argc) {
                throw std::invalid_argument("--config expects a path");
            }
            options.config = argv[++index];
        } else if (!argument.empty() && argument.front() == '-') {
            throw std::invalid_argument(std::format("unknown option: {}", argument));
        } else {
            options.file = argument;
        }
    }

    return options;
}

void PrintEngines(const std::vector<Script::EngineInfo>& engines) {
    std::println("embedded scripting engines:");
    for (const auto& engine : engines) {
        std::println("  {:<10} {:<12} {}", engine.name,
                     engine.available ? "available" : "unavailable", engine.version);
    }
}

void PrintCanvasDemo() {
    using Surface::Canvas;
    using Surface::Color;
    using Surface::Point;
    using Surface::Rect;
    using Surface::Size;
    using Surface::Style;
    using Surface::TextAttribute;

    constexpr std::size_t kWidth = 60;
    constexpr std::size_t kHeight = 14;

    const auto background = Color::Rgb(20, 22, 28);
    const auto ink = Color::Rgb(214, 220, 230);
    const auto muted = Color::Rgb(120, 130, 148);
    const auto accent = Color::Rgb(120, 205, 220);

    Canvas canvas{Size{.columns = kWidth, .rows = kHeight}};
    canvas.Clear(Style::Default().WithBackground(background));

    const auto barStyle = Style::Default()
                              .WithForeground(Color::Rgb(244, 248, 255))
                              .WithBackground(Color::Rgb(56, 70, 122))
                              .WithAttribute(TextAttribute::Bold);
    canvas.FillRect(Rect{.column = 0, .row = 0, .width = kWidth, .height = 1}, " ", barStyle);
    canvas.DrawString(Point{.column = 2, .row = 0}, "clavix  ·  canvas", barStyle);

    const auto frameStyle = Style::Default().WithForeground(Color::Rgb(74, 86, 108));
    canvas.FillRect(Rect{.column = 1, .row = 2, .width = kWidth - 2, .height = 1}, "─",
                    frameStyle);
    canvas.FillRect(Rect{.column = 1, .row = kHeight - 3, .width = kWidth - 2, .height = 1},
                    "─", frameStyle);
    for (std::size_t row = 3; row < kHeight - 3; ++row) {
        canvas.FillRect(Rect{.column = 1, .row = row, .width = 1, .height = 1}, "│", frameStyle);
        canvas.FillRect(Rect{.column = kWidth - 2, .row = row, .width = 1, .height = 1}, "│",
                        frameStyle);
    }
    canvas.DrawString(Point{.column = 1, .row = 2}, "┌", frameStyle);
    canvas.DrawString(Point{.column = kWidth - 2, .row = 2}, "┐", frameStyle);
    canvas.DrawString(Point{.column = 1, .row = kHeight - 3}, "└", frameStyle);
    canvas.DrawString(Point{.column = kWidth - 2, .row = kHeight - 3}, "┘", frameStyle);

    canvas.DrawString(Point{.column = 4, .row = 4}, "一个格子 = 一个可寻址单元",
                    Style::Default().WithForeground(ink));
    canvas.DrawString(Point{.column = 4, .row = 5}, "宽字符占两格：世界 · 编辑器 · 对齐",
                    Style::Default().WithForeground(accent));
    canvas.DrawString(Point{.column = 4, .row = 6}, "组合重音 e + ́  ·  制表符在排版层展开",
                    Style::Default().WithForeground(ink));

    const auto swatch = [&canvas](std::size_t column, Color color) {
        canvas.FillRect(Rect{.column = column, .row = 8, .width = 8, .height = 1}, " ",
                        Style::Default().WithBackground(color));
    };
    swatch(4, Color::Rgb(214, 88, 96));
    swatch(13, Color::Rgb(226, 170, 72));
    swatch(22, Color::Rgb(104, 186, 128));
    swatch(31, Color::Rgb(96, 148, 224));
    canvas.DrawString(Point{.column = 41, .row = 8}, "前景 / 背景色",
                    Style::Default().WithForeground(muted));

    const auto statusStyle = Style::Default()
                                 .WithForeground(Color::Rgb(226, 232, 240))
                                 .WithBackground(Color::Rgb(38, 44, 58));
    canvas.FillRect(Rect{.column = 0, .row = kHeight - 1, .width = kWidth, .height = 1}, " ",
                    statusStyle);
    canvas.DrawString(Point{.column = 1, .row = kHeight - 1}, " NORMAL ",
                    statusStyle.WithAttribute(TextAttribute::Reverse));
    canvas.DrawString(Point{.column = 9, .row = kHeight - 1}, "canvas-demo", statusStyle);
    canvas.DrawString(Point{.column = kWidth - 14, .row = kHeight - 1}, "1:1  ─  60x14 ", statusStyle);

    canvas.SetCursor(Point{.column = 6, .row = 6});

    const auto changed = canvas.Present();
    std::print("{}", Surface::ToAnsi(canvas));
    std::println("canvas: {}x{} cells, first frame damage {}x{} at ({},{}), cursor at {},{}",
                 kWidth, kHeight, changed.width, changed.height, changed.column, changed.row,
                 canvas.GetCursor().column, canvas.GetCursor().row);
}

} // namespace

int main(int argc, char** argv) {
    CliOptions options;
    try {
        options = ParseCli(argc, argv);
    } catch (const std::invalid_argument& error) {
        std::println(stderr, "{}", error.what());
        return 2;
    }

    if (options.showHelp) {
        PrintUsage();
        return 0;
    }
    if (options.showVersion) {
        std::println("{} {}", kProgramName, kVersion);
        return 0;
    }
    if (options.canvasDemo) {
        PrintCanvasDemo();
        return 0;
    }

    auto engines = Script::ProbeEngines();
    if (options.showEngines) {
        PrintEngines(engines);
        return 0;
    }

    Platform::StartLogging(Platform::DefaultLogPath());

    try {
        // Settings first: the runtime's worker count and the renderer's tab width
        // both come from here, and both have to be known before those objects are
        // constructed.
        auto settings = Config::DefaultConfig();
        if (!options.config.empty()) {
            settings = Config::LoadSync(options.config);
        }

        const auto workers = (settings.runtime.workerThreads > 0)
                                 ? static_cast<std::size_t>(settings.runtime.workerThreads)
                                 : std::size_t{0};
        Async::Runtime runtime{workers};
        LOG_INFO(quill::Frontend::get_logger("clavix"), "workers={} theme={} path={}",
                 runtime.WorkerCount(), settings.editor.theme,
                 Platform::DefaultLogPath().string());

        Core::Session session{runtime, options.file};
        Ops::OpRegistry registry;
        Ops::RegisterBuiltinOps(registry);
        Script::Control script{registry};

        if (!options.file.empty()) {
            runtime.AwaitSync(session.OpenFile());
        }

        // The command layer. Today the two halves share a process and the endpoint
        // is a queue; swapping it for a pipe or socket is the only change a remote
        // session needs.
        Protocol::MemoryEndpoint endpoint{runtime.Context().get_executor()};
        Server::Server backend{runtime, endpoint, session, registry, script};
        backend.Start();

        Ui::App frontend{endpoint};
        if (!frontend.Run()) {
            std::println(stderr, "fatal: standard input is not a console");
            endpoint.Close();
            runtime.Stop();
            Platform::StopLogging();
            return 1;
        }

        runtime.Stop();
    } catch (const std::exception& error) {
        std::println(stderr, "fatal: {}", error.what());
        Platform::StopLogging();
        return 1;
    }

    Platform::StopLogging();
    return 0;
}
