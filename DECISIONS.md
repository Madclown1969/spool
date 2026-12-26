# Design Decisions — Spool

## The Idea

**Spool** is a live edit and coding-agent time-machine for Omarchy. It discovers every git repository currently open across your Hyprland workspaces (and identifies which coding agent or editor is working inside each one), watches those trees directly via Linux `inotify`, and records every file save into a scrubbable, surgical-rewind tape.

Modern Linux developers routinely have two or three coding agents (`claude`, `codex`, `opencode`, `antigravity`, `gemini`) and an editor (`nvim`, `hx`) editing files across several Hyprland workspaces at once. Git only sees commits—not the 14 intermediate saves an agent made in 90 seconds before taking a wrong turn—and editor undo buffers are trapped inside one editor and blind to external writers. Spool fills the gap between individual saves and git commits at the desktop layer.

## Why a Standalone Native Wayland App (C++ & Qt Quick)

The prompt offered three forms: a standalone Wayland app, an Omarchy shell plugin, or a terminal app. **Spool is a standalone native Wayland app built in C++17 and Qt Quick** for three concrete reasons:

1. **Why not an Omarchy shell plugin (`omarchy-shell` / QML)?**
   - A bar widget or transient popup card does not have the viewport needed to scrub a multi-frame timeline tape alongside a file rail and unified diff with inline token highlights.
   - More importantly, `omarchy-shell` is a single long-lived process responsible for the bar, notifications, lock screen, and overlays. Recursive `inotify` watch tables, SHA-256 blob hashing, Myers diffs, and `/proc` subtree walks belong in an isolated process that can be tiled beside an agent terminal or closed when not needed—never inside the compositor shell.

2. **Why not a terminal app (TUI)?**
   - A TUI steals a terminal slot and cannot render a sub-pixel scrubbable timeline ruler with dual-sided logarithmic churn bars, smooth animated playhead scrubbing, crisp proportional UI chrome paired with monospace code gutters, Hyprland `decoration:rounding` fidelity, or Omarchy's live light/dark Material palette and 50-language RTL layout mirroring.
   - At the same time, terminal workflows and coding agents *do* benefit from scripting Spool, so the same binary exposes a zero-display CLI (`spool status`, `spool log`, `spool diff`, `spool snapshot`, `spool rewind`) using `QT_QPA_PLATFORM=offscreen` before `QGuiApplication` initializes.

3. **Why C++17 + Qt Quick specifically?**
   - It matches Omarchy's own native app architecture (Omacut, Folio, Plain, Hype, Signed, Omawrite, Omacalc): single native binary, sub-200ms launch, live `colors.toml` theming, live Hyprland rounding via `.socket2.sock`, live `Translator` i18n, `xdg-desktop-portal` file picking, and offscreen verification via `omarchy agent look app`.
   - C++ gives direct, zero-overhead access to Linux `sys/inotify.h`, `/proc`, Unix domain sockets (`QLocalSocket`), `QSocketNotifier`, and `QSaveFile`.

## Technical Architecture

- **100% Event-Driven, Zero Polling**
  - **Filesystem changes** use `inotify_init1(IN_NONBLOCK | IN_CLOEXEC)` wrapped in a `QSocketNotifier` (`src/inotify_watcher.cpp`). Multi-file save bursts are coalesced over a 150ms settle window into atomic tape frames, while build artifacts, VCS internals, and editor swap/temp files (`*.swp`, `*~`, `4913`, `.git`, `build`, `node_modules`) are ignored.
  - **Workspace & agent discovery** listens on Hyprland's `.socket2.sock` (`openwindow`, `closewindow`, `movewindow`, `activewindow`, `workspace`, `windowtitlev2`), queries `hyprctl clients -j` asynchronously, and walks `/proc/<pid>/task/*/children`, `comm`, `cmdline`, and `cwd` (`src/hypr_watcher.cpp`). Checking `cmdline` for coding agents before generic runtimes ensures wrapped agents such as `node /usr/bin/claude` are attributed to `claude` rather than `node`.
  - **Theme & rounding** follow `~/.local/state/omarchy/current/theme/colors.toml` via `QFileSystemWatcher` and `decoration:rounding` via Hyprland's `configreloaded>>` event (`src/theme.cpp`).

- **Content-Addressed Local Tape & Atomic Rewinds**
  - Each repository's tape is stored under `$XDG_STATE_HOME/spool/tapes/<repo-hash>/` (`~/.local/state/spool/tapes/` by default) with blobs deduplicated by SHA-256 and `tape.json` written atomically via `QSaveFile` (`setDirectWriteFallback(false)`).
  - Every frame stores a snapshot map (`relPath -> blobHash`) so comparing *any* two frames (`A ↔ B` via `M`) or rewinding any file to any earlier frame is instant.
  - Rewinding a file (`R`) or a single hunk (`X`) writes atomically with `QSaveFile`, temporarily suppresses the matching `inotify` path to avoid echo frames, and records a new `rewind` frame on the tape so **every rewind is itself non-destructive and undoable with `Ctrl+Z`**.

- **In-Process Diff Engine & Inline Highlights**
  - `src/diff_engine.cpp` implements Myers shortest-edit-script diffing with prefix/suffix trimming and a distance guard so scrubbing frames updates at 60fps with zero subprocess spawning.
  - Paired delete/insert lines compute common-prefix/suffix character spans so modified tokens are highlighted inline (HTML-escaped with non-breaking spaces in `src/DiffRow.qml` so indentation and `<`/`>` syntax never distort).

- **Local-First Optional AI (No Chat Box)**
  - Pressing `S` queries local Ollama (`127.0.0.1:11434` only—loopback-restricted) on demand to synthesize a one-line engineering summary and regression flag for the current frame or `A ↔ B` range.
  - If Ollama is offline or has no local instruct models installed, Spool immediately falls back to a deterministic structural summary (files touched, detected function/class symbols, and high-churn file warnings).

## Trade-offs & Future Directions

- **Single-process daemonless capture:** Spool records live `inotify` frames while open (and seeds recent git commits plus working-tree changes on open). Adding an optional `systemd --user` background recorder unit (`spool daemon`) sharing the exact same `TapeStore` format is a natural next step for users who want 24/7 capture even when the window is closed.
- **inotify watch budget:** Each watched repo caps recursive watches at 1,200 directories and reports a clear in-window warning if `ENOSPC` is hit rather than silently dropping events.
- **No external syntax-highlighting parser:** Keeping the binary dependency-free (Qt6 only) keeps builds fast and packaging clean; adding lightweight per-language keyword tinting on top of `DiffRow.qml` is straightforward later without changing the core data model.
