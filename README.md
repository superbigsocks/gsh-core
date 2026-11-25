# GSH core

GSH is a customizable shell front end written in C11. It has its own line editor,
history, aliases, completion, themes and screensaver, and can hand ordinary
commands to a real underlying shell.

This repository is organized by platform:

```text
gsh-core/
  core/          Portable code shared by every frontend (config parsing, line
                 editor, history, aliases, completion, native built-ins, and a
                 platform layer for POSIX and Windows)
  windows/       GSH for Windows: console UI with a persistent PowerShell backend
  macos/         GSH for macOS: the same experience with a persistent zsh backend
  standalone/    GSH with only its own native built-ins; runs on Windows and macOS
  build.sh       macOS/Linux build script (gsh and gsh-standalone)
  CMakeLists.txt Builds whatever applies to the current OS
```

Keep the sibling repositories next to this one; the default configs point at them:

```text
gsh/
  gsh-core/            this repository
  gsh-config/          runtime settings for the Windows frontend
  gsh-customization/   themes and screensaver presets
```

## Which GSH should I use?

| Frontend | Platforms | Commands are run by | Executable |
| --- | --- | --- | --- |
| [windows](windows/README.md) | Windows | Persistent PowerShell (or native) | `build\gsh.exe` |
| [macos](macos/README.md) | macOS | Persistent zsh (or native) | `build/gsh` |
| [standalone](standalone/README.md) | Windows, macOS | GSH native built-ins only | `build/gsh-standalone` |

## Build

macOS:

```sh
./build.sh --test
build/gsh
```

Windows (PowerShell, with MSYS2 UCRT64 GCC on PATH):

```powershell
.\windows\build.ps1 -Test
.\build\gsh.exe --window
```

Or with CMake on either platform:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

Executables are written directly into `build/` because each frontend finds its
default config relative to the executable. Use `--config <file>` or the
`GSH_CONFIG` environment variable to point somewhere else.

See [core/README.md](core/README.md) for how the shared code is organized.
