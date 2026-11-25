# GSH standalone

GSH with no underlying shell: only GSH's own native built-ins, plus direct
launching of other programs. The same source builds on macOS and Windows.

## Build and run

macOS, from the repository root:

```sh
./build.sh --test
build/gsh-standalone
```

Windows (PowerShell):

```powershell
.\windows\build.ps1 -Test
.\build\gsh-standalone.exe
```

The default config is `standalone/config/shell.ini`, found relative to the
executable in `build/`. Use `--config <file>` or `GSH_CONFIG` to choose another.

## Commands

| Command | Description |
| --- | --- |
| `cd [path]`, `cd -`, `pwd` | Change or show the directory (no argument: home) |
| `ls [-a] [paths]`, `ll` | List contents; directories end with a separator |
| `mkdir [-p]`, `touch`, `rmdir` | Create directories/files, remove empty directories |
| `cp [-r] src dst`, `mv src dst` | Copy or move; never overwrites |
| `rm [-r] paths` | Delete; refuses the filesystem root, home, the current directory and their parents; never follows links |
| `cat`, `echo` | Print files or words |
| `alias`, `unalias`, `history [-c]` | Session aliases and history |
| `clear`, `theme`, `saver`, `reload`, `status`, `help`, `exit [0-255]` | Shell control |

Anything else runs as a program found on PATH, with the current directory and
environment. The standalone shell has no pipes or redirection; use
`sh -c '...'` on macOS or `cmd /c ...` on Windows when you need them.

## Tests

`standalone/tests/integration.sh` runs file operations, safety guards, aliases,
unknown commands, exit codes and `-c` in script mode.
