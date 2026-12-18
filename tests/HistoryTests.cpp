#include "Support.hpp"

#include <doctest.h>

#include "clavix/core/History.hpp"

#include <format>
#include <string>

namespace Clavix::Tests {

namespace {

// The operation tree: undo, redo and the branch a redo must not lose.
void RunHistoryChecks(Async::Runtime& runtime, CheckList& checks) {
    auto expect = [&checks](std::string_view label, bool passed, const std::string& actual) {
        Expect(checks, label, passed, actual);
    };

    Core::Session session{runtime, {}};
    Core::History history;
    AttachHistory(session, history);

    // One insert-mode session is one undo step.
    session.SetText("alpha");
    history.Reset();
    TypeText(session, U"i");
    TypeText(session, U"XYZ");
    Press(session, Core::Key::Escape);
    expect("history: typing in insert mode is one node",
           history.NodeCount() == 1 && session.Text() == "XYZalpha",
           std::format("nodes={} text={}", history.NodeCount(), session.Text()));

    TypeText(session, U"u");
    expect("history: u removes the whole insert block", session.Text() == "alpha", session.Text());

    TypeText(session, U"\x12");
    expect("history: Ctrl-R restores it", session.Text() == "XYZalpha", session.Text());

    // Branches: undo, edit elsewhere, and the abandoned future must survive.
    session.SetText("one");
    history.Reset();
    TypeText(session, U"i");
    TypeText(session, U"A");
    Press(session, Core::Key::Escape);
    TypeText(session, U"i");
    TypeText(session, U"B");
    Press(session, Core::Key::Escape);
    const auto bothEdits = session.Text();

    TypeText(session, U"u");
    const auto afterUndo = session.Text();
    TypeText(session, U"i");
    TypeText(session, U"C");
    Press(session, Core::Key::Escape);
    const auto branched = session.Text();

    const auto nodes = history.NodeCount();
    const auto branches = history.BranchCount();

    TypeText(session, U"u");
    const auto backToFork = session.Text();
    TypeText(session, U"\x12");
    const auto redone = session.Text();

    expect("history: undoing then editing forks the tree",
           bothEdits == "BAone" && afterUndo == "Aone" && branched == "CAone" && nodes == 3 &&
               branches == 1,
           std::format("both={} undo={} branch={} nodes={} branches={}", bothEdits, afterUndo,
                       branched, nodes, branches));

    expect("history: redo follows the newest branch, not the abandoned one",
           backToFork == "Aone" && redone == "CAone",
           std::format("fork={} redone={}", backToFork, redone));

    // Undo past the root is a no-op that reports itself honestly.
    while (history.CanUndo()) {
        TypeText(session, U"u");
    }
    TypeText(session, U"u");
    expect("history: undo stops at the root", !history.CanUndo() && history.Depth() == 0,
           std::format("depth={}", history.Depth()));

    session.SetEditSink({});
    session.SetUndoHandler({});
}

} // namespace

TEST_SUITE("history") {
TEST_CASE("operation tree keeps branches across undo and redo") {
    Async::Runtime runtime;
    CheckList checks;
    RunHistoryChecks(runtime, checks);
    Verify(checks);
}
}
} // namespace Clavix::Tests
