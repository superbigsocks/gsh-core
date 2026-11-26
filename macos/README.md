# GSH for macOS

GSH on macOS, backed by a persistent zsh session, the same way GSH for Windows
is backed by PowerShell. GSH provides the prompt, line editor, history, Tab
completion, themes and screensaver; zsh runs every ordinary command line verbatim.
Pipelines, redirection, globbing, variables, functions, aliases, job syntax,
`for`/`if` blocks and installed programs work as they would in zsh.

## Build and run

From the repository root:

```sh
./build.sh --test
build/gsh
```

The default config is `macos/config/shell.ini`, found relative to `build/gsh`.
Use `--config <file>` or `GSH_CONFIG` to choose another one.

```text
Usage: gsh [--config file] [--backend zsh|native] [-c command]
```

### Open a new window

After building, run this from the repository root:

```sh
./macos/open-window.sh
```

This opens GSH in a new Terminal.app window. macOS may ask for permission to
control Terminal. The new session uses Terminal's environment and starting
directory, not those of the calling shell; the launcher takes no arguments.
It is a separate script, not a `gsh --window` option.

## How the zsh session works

- One `zsh -i` process runs for the whole GSH session on its own pseudo-terminal,
  so variables, functions, aliases, options and the working directory persist.
- GSH hides zsh's own prompt and reads zsh's exit status and directory after each
  command. `status` shows the last exit code, and `$?` works normally in zsh.
- While a command runs, keystrokes go straight to it. Interactive programs (`vim`,
  `less`, `top`, `read`) work, and Ctrl+C interrupts the running program.
- Unfinished constructs (`for i in 1 2`, an open quote) show a `> ` continuation
  prompt. Ctrl+C or Ctrl+D there abandons the construct.
- Tab completion asks zsh for command, alias, function and `$parameter` names,
  and completes paths natively (`cd` and `pushd` complete only directories).
- `cd` in zsh moves GSH too, and `gsh cd` moves zsh.

## Settings (`macos/config/shell.ini`)

| Key | Meaning |
| --- | --- |
| `execution_backend` | `zsh` (default) or `native`. A change needs a restart. |
| `zsh_executable` | zsh to run, default `/bin/zsh`. |
| `zsh_profile` | `1` loads your `~/.zshenv`, `~/.zprofile` and `~/.zshrc`, and saves zsh history to your usual `HISTFILE`. `0` (default) starts clean. |
| `theme_file`, `saver_file`, `idle_seconds`, `history_size`, `title`, `prompt` | Same as the other frontends. |

GSH keeps control of the prompt and editor even with `zsh_profile=1`, so prompt
themes and zle plugins from your `.zshrc` have no visible effect.

## GSH commands

`gsh-help`, `gsh-clear`, `theme <file>`, `saver [file]`, `reload`, `status` and
`exit [n]` are handled by GSH. Prefix any native built-in with `gsh` to run GSH's
version instead of zsh's, for example `gsh ls` or `gsh cp -r src dst`. `alias`
and `unalias` go to zsh.

## Shortcuts

Up/Down history, Tab/Shift+Tab completion, Ctrl+A/E/B/F/U/K/W/L editing,
Ctrl+G screensaver, Ctrl+C cancel, Ctrl+D on an empty line exits.

## Known limitations

- When stdin is not a terminal (`printf 'cmd\n' | gsh`), lines are run as a
  script; a command there that itself reads stdin waits for input that never comes.
- Only the first line of a multi-line construct is kept in GSH's history.
- `icon_file` is ignored on macOS.

## Tests

`macos/tests/integration.sh` checks state persistence, directory syncing,
continuation lines, exit codes, `-c`, and temp-file cleanup, and then runs
`macos/tests/interactive.py`. That script drives GSH through a real
pseudo-terminal to cover hidden echo, Ctrl+C, typed input to programs,
completion, history and the window size.
