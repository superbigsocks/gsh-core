# core

Portable code shared by every GSH frontend. Nothing here depends on a particular
underlying shell.

| File | Purpose |
| --- | --- |
| `include/gsh.h`, `src/core.c` | Config, theme and screensaver parsing, command-line tokenizing, Windows argument quoting, idle timing. Used by all frontends, including Windows. |
| `include/gsh_platform.h` | OS layer interface: terminal, filesystem, processes, time. |
| `src/platform_posix.c` | OS layer for macOS and other POSIX systems. |
| `src/platform_win.c` | OS layer for Windows (VT console mode, Win32 files and processes). |
| `include/gsh_shell.h` | Shared shell API, including the `GshBackend` interface. |
| `src/session.c` | Lists, history and aliases. |
| `src/complete.c` | Tokenizing at the cursor, path/command completion, quoting of candidates. |
| `src/lineedit.c` | UTF-8 aware line editor (history, Tab completion, Ctrl shortcuts, idle screensaver). |
| `src/screen.c` | Themes, window title, clearing and screensavers using ANSI/OSC sequences. |
| `src/builtins.c` | The native command engine (`cd`, `ls`, `cp`, `rm`, `alias`, ...) with safety guards. |
| `src/shell.c` | `gsh_shell_main`: argument parsing, config loading, the prompt loop and routing between GSH commands and the backend. |

## Backends

A frontend supplies one or more `GshBackend`s to `gsh_shell_main`:

- `gsh_native_backend` (in `builtins.c`) runs GSH's own built-ins and launches
  other programs directly.
- `macos/src/zsh_backend.c` keeps one zsh process alive on a pseudo-terminal.

When a backend other than native is active, GSH still owns the prompt and editor.
Lines whose first word is a GSH command (`gsh`, `gsh-help`, `gsh-clear`, `theme`,
`saver`, `reload`, `status`, `exit`) run natively. `gsh <command>` forces any
native built-in; everything else goes to the backend unchanged.

The Windows frontend predates this layer and keeps its own console code in
`windows/src`, sharing `core.c` and `gsh.h`.

## Tests

- `tests/test_core.c`: config, theme, saver, parser, path and idle tests (all platforms).
- `tests/test_shell.c`: history, aliases, tokens and completion replacement.
