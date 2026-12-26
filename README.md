# Spool

A live edit and coding-agent time-machine for Omarchy.

![Spool comparing frames across a repository tape](docs/screenshot.png)

Spool automatically discovers every git repository open across your Hyprland workspaces (and identifies which coding agent or editor—`claude`, `codex`, `antigravity`, `opencode`, `nvim`, `hx`—is active in each one), watches them live via Linux `inotify`, and records every file save into a scrubbable, surgical-rewind tape.

## What it does

- **Zero-setup Hyprland discovery:** Reads Hyprland's live event socket and `/proc` process trees to find every open repository, its workspace badge, and its active coding agent or editor. Press `G` to jump straight back to that Hyprland window.
- **Live magnetic-tape timeline:** Every file save—even uncommitted intermediate agent edits—appears as a frame on a scrubbable timeline with green/red churn bars and actor pips.
- **Any-frame `A ↔ B` compare:** Press `M` to pin Frame A, then scrub to Frame B to inspect the net diff across any stretch of edits.
- **Surgical, undoable rewind:** Rewind a single file (`R`) or a single diff hunk (`X`) atomically via `QSaveFile`. Every rewind records a new frame on the tape so `Ctrl+Z` restores your pre-rewind bytes.
- **Local-first summaries:** Press `S` to summarize a frame or `A ↔ B` span using local Ollama (`127.0.0.1:11434`), with an instant deterministic structural summary fallback (changed symbols + churn alerts) when Ollama isn't running.
- **Native Omarchy citizen:** Follows your Omarchy light/dark theme, Hyprland window rounding, and language live (including RTL mirroring), and ships a headless CLI for scripts and agents.

## Keyboard Shortcuts

| Keys | Action |
| --- | --- |
| `H` / `L` or `Left` / `Right` | Scrub backward / forward through tape frames |
| `Shift+H` / `Shift+L` or `Home` / `End` | Jump to baseline / latest frame |
| `J` / `K` or `Down` / `Up` | Next / previous changed file |
| `N` / `P` | Next / previous diff hunk |
| `M` | Pin or clear Mark A to compare `A ↔ B` |
| `R` / `X` | Rewind current file / selected hunk (with confirmation) |
| `Ctrl+Z` | Undo last rewind |
| `G` | Jump to the Hyprland window owning this repo |
| `F` | Toggle Live Follow mode |
| `Space` | Pause or resume live capture |
| `U` | Toggle 3-line context vs full file diff |
| `S` | Summarize current frame or `A ↔ B` range |
| `C` | Capture a working-tree snapshot now |
| `Tab` / `O` | Switch repo / watch another folder (xdg-desktop-portal) |
| `B` | Show or hide sidebar |
| `?` | Show or hide shortcuts overlay |
| `Q` | Quit |

## Headless CLI

Spool also runs without a display for shell scripts and coding-agent hooks:

```bash
spool status --json
spool log [repo] --limit 20 --json
spool snapshot [repo] --actor claude --label "Before refactor" --json
spool diff <repo> <frameA> <frameB> [--file path] [--json]
spool rewind <repo> <frameId> <file> --json
```

## Build, Test, and Install

```bash
bin/build
bin/test
cmake --install build --prefix ~/.local
```

See [DECISIONS.md](DECISIONS.md) for the form choice and architectural rationale.
