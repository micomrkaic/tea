# tea-qt — the Qt desktop shell

tea-qt is the third frontend over the one tea core, next to the
readline REPL (`./tea`) and the browser build (`web/`).  It is a
native Qt6 Widgets application:

- a **terminal-style console**: the prompt lives at the tail of the
  results document and input interleaves with output exactly as in
  the CLI — Tab completion, Up/Down history, read-only scrollback,
  and the usual line-editing keys (see "Keys at the prompt" below).
  Output ordering is protocol-guaranteed: the worker writes an EOL
  sentinel down both captured fds and the prompt appears only after
  every byte of a command's output has drained; any output that
  arrives while a prompt is showing inserts above it, so the editable
  tail can never be polluted;
- a **do-file editor** dock: open/save/run file/run selection; running
  writes the buffer to a temp file and feeds it through `do`, so what
  you see is what runs, no save required (Ctrl+R / Ctrl+Shift+R);
- a virtual-scrolling **data browser** over the live frame (zero
  copies, value labels rendered, 1-based observation numbers);
- a variables pane (double-click inserts the name at the prompt) and
  a history pane (double-click reruns);
- an SVG **plots dock** that picks up `tea_graph.svg` as graph
  commands write it — baselined at startup, so a stale graph from an
  earlier session in the same directory never surfaces;
- a **Break** toolbar action, honored at the next command boundary;
- a **theme switch**, a **console font** setting and a **remembered
  window layout** (see "Look and layout" below).

## Keys at the prompt

The prompt edits like a readline prompt.  The chords use the Control
key on every platform, the physical Control key on macOS included.

| Key | Does |
|---|---|
| Ctrl+A / Ctrl+E | start / end of the line |
| Ctrl+B / Ctrl+F | back / forward one character |
| Ctrl+K | kill from the cursor to the end of the line |
| Ctrl+U | kill from the start of the line to the cursor |
| Ctrl+W | kill the word before the cursor |
| Ctrl+Y | yank back the last thing killed |
| Ctrl+P / Ctrl+N, Up / Down | previous / next command in the history |
| Ctrl+R | search the history backwards as you type |
| Tab | complete a command, variable or file name |

During a Ctrl+R search the prompt reads `(reverse-i-search)'text':`
and the line shows the newest command that contains the text (case
is ignored).  Ctrl+R again steps to the next older match, Backspace
shortens the text, Enter runs the match, Esc or Ctrl+G puts back the
line you had, and any movement key keeps the match for editing.
Ctrl+R on an empty search repeats the last one.

Ctrl+D is not a line-editing key here: it is the window's shortcut
for "Run do-file…".  Use Delete.  Select All moved to the console's
right-click menu, since Ctrl+A now goes to the start of the line
(on macOS, Cmd+A still selects all).

## Look and layout

Everything here is under the **View** menu and is remembered between
sessions.

- **Theme**: System, Light or Dark.  System is whatever style and
  colors the desktop hands to Qt applications.  Light and Dark switch
  to Qt's Fusion style with tea's own palettes, because Fusion is the
  one style that takes a palette on every platform; the switch is
  immediate and needs no restart.  Plots keep a white page in every
  theme.
- **Console font…**: any fixed-pitch font installed on the machine.
  The default is the desktop's own fixed-pitch font.  Larger text
  (Ctrl++), Smaller text (Ctrl+-) and Default font (Ctrl+0) apply to
  the console, the history pane and the do-file editor together.
  Menus and dialogs always use the desktop's interface font.
- **Layout**: docks can be dragged, stacked as tabs, floated or
  closed, and the window comes back the way it was left.  Reset
  layout returns to the arrangement tea-qt ships with.

The settings live where Qt keeps them for the platform
(`~/.config/tea/tea-qt.conf` on Linux, the preferences system on
macOS, the registry on Windows).  Deleting them restores the
defaults.  The plots dock always starts hidden: it appears when a
graph command draws something.

## Architecture

- The core stays pure C17.  `gui/tea_qt.cpp` is the only C++
  translation unit in the tree, and it talks to the core exclusively
  through the neutral embedding API `src/tea_embed.h` — the same
  surface the browser frontend uses.  GUI code never includes a core
  header.
- All embed calls run on a worker `QThread`; the UI never blocks on
  a running command.  The single any-thread call is
  `tea_embed_interrupt()` (the Break button), a cooperative flag the
  interpreter polls at every command boundary — each do-file line,
  each loop iteration — so a runaway `foreach` stops at the next
  line without corrupting the frame mid-command.
- The data and variables models are `QAbstractTableModel`s reading
  the frame in place through the embed accessors, refreshed BETWEEN
  commands only (full model reset on command completion).
- stdout/stderr are captured at the fd level (pipes + reader
  threads), so every core TU's output — including estimation tables —
  reaches the results pane uniformly, with zero core changes.

## Building

    make gui        # or: make qt      -> ./tea-qt
    make gui-test   # headless gate: offscreen window runs a do-file
                    # through the worker, asserts output + models
    make embed-test # the interrupt-contract gate (core-level)

Linux needs qt6-base-dev + qt6-svg-dev; macOS: brew install qt6
(then macdeployqt for a self-contained .app — planned, not yet
wired).  Qt is linked dynamically under LGPLv3; tea remains GPLv3.

## Testing

`make gate` runs both native regression suites, the decaf leak
check, the embed interrupt gate, and — when Qt is present — the
headless GUI smoke.  The GUI is not an untested surface: the smoke
constructs the real window offscreen, runs a real do-file through
the real worker thread, and asserts the captured output and both
model dimensions.  It then drives every key in the table above
through the console's own key handler and checks the line after each
one, and switches the theme to Dark, to Light and back to System.
The smoke never reads or writes the saved settings.

## Planned (v1.1+)

- syntax highlighting (QSyntaxHighlighter) in the do-file editor
- `make gui-decaf`: the same shell over the decaf tier — a native
  "decaf tea.app" data-management application with no terminal
  anywhere
- macdeployqt packaging for a drag-installable macOS bundle
