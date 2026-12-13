#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "clavix/core/TextBuffer.hpp"
#include "clavix/core/View.hpp"

namespace Clavix::Core {

/// One node of the operation tree.
///
/// The tree -- not a stack -- because undo is allowed to branch: undo three steps,
/// type something else, and the abandoned future must still be reachable by redo.
/// Every node owns the primitives that take the document from its parent's state
/// to its own, so replay never has to recompute a diff.
struct HistoryNode {
    std::size_t id{0};
    /// 0 is the root (the state the document was opened in).
    std::size_t parent{0};
    std::vector<std::size_t> children{};
    /// The branch redo follows; 0 when this node has no child yet.
    std::size_t preferredChild{0};
    std::vector<LineEdit> edits{};
    CursorPosition cursorBefore{};
    CursorPosition cursorAfter{};
    std::string label{};
};

/// The operation tree behind `u` and Ctrl-R.
///
/// It lives on the back-end, next to the document it describes. The front-end only
/// sees the result through the next frame, which is exactly why undo has to be
/// designed together with the command layer rather than bolted on afterwards.
class History {
public:
    History();

    /// Drop every node and start again from the current document state.
    void Reset();

    /// Append one edit as a child of the current node. An empty journal is
    /// ignored, so callers can push unconditionally.
    ///
    /// `merge` folds the journal into the current node instead of creating one,
    /// which is what keeps a whole insert-mode session down to a single undo step
    /// while still giving every normal-mode command its own node. It only applies
    /// when the current node is a leaf, so typing after an undo branches instead
    /// of rewriting history.
    void Push(std::string label, std::vector<LineEdit> edits, CursorPosition before,
              CursorPosition after, bool merge = false);

    /// Step towards the root. Returns the cursor the document had before the
    /// undone edit, or nullopt when already at the root.
    [[nodiscard]] auto Undo(TextBuffer& buffer) -> std::optional<CursorPosition>;

    /// Step into the preferred child. Returns the cursor after the redone edit,
    /// or nullopt when there is no branch to follow.
    [[nodiscard]] auto Redo(TextBuffer& buffer) -> std::optional<CursorPosition>;

    [[nodiscard]] auto CanUndo() const noexcept -> bool { return _current != 0; }
    [[nodiscard]] auto CanRedo() const noexcept -> bool {
        return _nodes[_current].preferredChild != 0;
    }

    /// Nodes excluding the root, i.e. the number of undoable operations.
    [[nodiscard]] auto NodeCount() const noexcept -> std::size_t { return _nodes.size() - 1U; }
    /// Nodes that have more than one child: the abandoned futures.
    [[nodiscard]] auto BranchCount() const noexcept -> std::size_t;
    /// Distance from the root; 0 means "everything undone".
    [[nodiscard]] auto Depth() const noexcept -> std::size_t;

    [[nodiscard]] auto Label() const -> const std::string& { return _nodes[_current].label; }
    [[nodiscard]] auto RedoLabel() const -> const std::string& {
        const auto child = _nodes[_current].preferredChild;
        return (child == 0) ? _nodes[0].label : _nodes[child].label;
    }

    [[nodiscard]] auto Nodes() const noexcept -> const std::vector<HistoryNode>& { return _nodes; }
    [[nodiscard]] auto Current() const noexcept -> std::size_t { return _current; }

private:
    std::vector<HistoryNode> _nodes;
    std::size_t _current{0};
};

} // namespace Clavix::Core
