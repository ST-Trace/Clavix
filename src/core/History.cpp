#include "clavix/core/History.hpp"

#include <utility>

namespace Clavix::Core {

History::History() {
    Reset();
}

void History::Reset() {
    _nodes.clear();
    _nodes.push_back(HistoryNode{.id = 0, .parent = 0, .label = {}});
    _current = 0;
}

void History::Push(std::string label, std::vector<LineEdit> edits, CursorPosition before,
                   CursorPosition after, bool merge) {
    if (edits.empty()) {
        return;
    }

    auto& current = _nodes[_current];
    if (merge && current.id != 0 && current.children.empty() && current.label == label) {
        // Same undo block: append the primitives. Replay stays correct because the
        // new edits happened after the ones already recorded.
        current.edits.insert(current.edits.end(), edits.begin(), edits.end());
        current.cursorAfter = after;
        return;
    }

    const auto id = _nodes.size();
    current.children.push_back(id);
    current.preferredChild = id;

    _nodes.push_back(HistoryNode{.id = id,
                                 .parent = _current,
                                 .children = {},
                                 .preferredChild = 0,
                                 .edits = std::move(edits),
                                 .cursorBefore = before,
                                 .cursorAfter = after,
                                 .label = std::move(label)});
    _current = id;
}

auto History::Undo(TextBuffer& buffer) -> std::optional<CursorPosition> {
    if (_current == 0) {
        return std::nullopt;
    }

    const auto& node = _nodes[_current];
    buffer.ApplyInverse(node.edits);

    const auto restore = node.cursorBefore;
    _current = node.parent;
    return restore;
}

auto History::Redo(TextBuffer& buffer) -> std::optional<CursorPosition> {
    const auto child = _nodes[_current].preferredChild;
    if (child == 0) {
        return std::nullopt;
    }

    const auto& node = _nodes[child];
    buffer.ApplyForward(node.edits);

    const auto restore = node.cursorAfter;
    _current = child;
    return restore;
}

auto History::BranchCount() const noexcept -> std::size_t {
    std::size_t branches = 0;
    for (const auto& node : _nodes) {
        if (node.children.size() > 1U) {
            ++branches;
        }
    }
    return branches;
}

auto History::Depth() const noexcept -> std::size_t {
    std::size_t depth = 0;
    for (auto id = _current; id != 0; id = _nodes[id].parent) {
        ++depth;
    }
    return depth;
}

} // namespace Clavix::Core
