# Clavix

A terminal editor: Vim-style modal editing, a back-end that owns the screen and
renders it cell by cell, an operation tree for undo, and one operation table that
both the command line and the scripting layer drive.

## Architecture

```
┌─────────────────────────────────┐   ┌─────────────────────────────────┐
│ front-end                   ui/ │   │ back-end                server/ │
├─────────────────────────────────┤   ├─────────────────────────────────┤
│ Terminal   raw keys in,         │   │ Session    buffer, modes        │
│            ANSI cells out       │   │ Renderer   view -> Canvas       │
│ App        key -> Operation     │   │ History    operation tree       │
│            Frame -> cells       │   │ to come:   lsp, lua             │
└───────────────┬─────────────────┘   └───────────────┬─────────────────┘
                │                                     │
                │ Operation                           │ Frame
                ▼                                     ▼
┌───────────────┴─────────────────────────────────────┴─────────────────┐
│ command layer                                               protocol/ │
├───────────────────────────────────────────────────────────────────────┤
│ Endpoint   upstream queue of Operation,                               │
│            latest-frame mailbox of Frame                              │
│                                                                       │
│ This is the seam. A pipe or a socket drops in                         │
│ here; nothing above it changes. On the wire the                       │
│ encoding is msgpack; frames coalesce every                            │
│ 16 ms, so a burst of typing is a single paint.                        │
└───────────────────────────────────────────────────────────────────────┘
```

* **The back-end owns the screen.** `core::Renderer` decides every glyph, every
  colour and where the caret sits. The front-end never guesses what a cell should
  contain; it paints what it is handed, and only the cells that changed.
* **The seam is one class.** `protocol::Endpoint` is a thread-safe queue one way
  and a latest-frame mailbox the other. Swapping it for a pipe or a socket leaves
  both sides untouched.
* **`core::History` is a tree, not a stack.** Undo, edit somewhere else, and the
  abandoned future stays reachable by redo. A whole insert session collapses into
  one node.
* **One operation table.** `Ops::OpRegistry` is the only way to act on the
  document. `:op <name> [args...]` reaches it from the command line today, and
  the scripting layer will bind exactly the same table.
* **Two serializations.** Configuration is JSON through glaze; the wire format is
  msgpack through glaze's own MessagePack back-end, with positional schemas (no
  field names on the wire) declared next to the types.
