#include "Support.hpp"

#include <doctest.h>

#include "clavix/config/Config.hpp"
#include "clavix/lsp/Protocol.hpp"
#include "clavix/ops/Registry.hpp"
#include "clavix/script/Control.hpp"

#include <string>

namespace Clavix::Tests {

TEST_SUITE("foundation") {
TEST_CASE("scripting engines are linked and usable") {
    const auto engines = Script::ProbeEngines();
    CHECK(!engines.empty());
    for (const auto& engine : engines) {
        CHECK_MESSAGE(engine.available, engine.name << " is linked but not usable");
    }
}

TEST_CASE("config round-trips through JSON") {
    const auto settings = Config::DefaultConfig();
    std::string error;
    const auto parsed = Config::ParseJson(Config::SerializeJson(settings), error);
    CHECK_MESSAGE(parsed.has_value(), error);
    if (parsed) {
        CHECK(parsed->editor.tabWidth == settings.editor.tabWidth);
    }
}

TEST_CASE("lsp initialize request is content-length framed") {
    const auto initialize = Lsp::MakeInitializeRequest(1, "file:///c%3A/work");
    const auto framed = Lsp::FrameMessage(initialize);
    CHECK(!initialize.empty());
    CHECK(framed.starts_with("Content-Length:"));
}

TEST_CASE("operation table binds and exercises built-in operations") {
    Async::Runtime runtime;
    Core::Session session{runtime, {}};
    Ops::OpRegistry registry;
    Ops::RegisterBuiltinOps(registry);

    Script::Control script{registry};
    CHECK(script.Bindings().size() == registry.Size());

    const auto text = runtime.AwaitSync(ExerciseOps(registry, session));
    CHECK(text == "alpha\nbeta\ngamma");
}
}
} // namespace Clavix::Tests
