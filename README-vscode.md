# Running GSH in VS Code

Open the parent `gsh-shell` folder in VS Code so its `.vscode` tasks and debug
configurations are available.

## Prerequisites

- Windows with the VS Code **C/C++** extension installed.
- MSYS2 UCRT64 GCC and GDB installed at `C:\msys64\ucrt64\bin`.
- Add that `bin` directory to PATH and restart VS Code after changing PATH.
- Keep `gsh-config` and `gsh-customization` next to `gsh-core`.

CMake is not required for the tasks below.

## Build, Run, and Test

| Action | How |
| --- | --- |
| Build | `Ctrl+Shift+B` (runs `build.ps1`) |
| Build and run all tests | Command Palette > **Tasks: Run Test Task** |
| Run the shell | **Tasks: Run Task** > `gsh: run in new window` |
| Debug the shell | Select **Debug gsh** in the Run and Debug view, then press `F5` (opens its own console) |
| Debug the unit tests | Select **Debug gsh unit tests** in the Run and Debug view, then press `F5` |

Open the Command Palette with `Ctrl+Shift+P`. The run task builds the shell
before launching it. The test task builds and runs the unit, command integration,
existing-console, and own-window console tests.

## Troubleshooting

- Close a running shell with `exit` before rebuilding or running all tests.
  Windows cannot overwrite a running executable and reports "Permission denied".
- Use the project tasks above, not **C/C++: build active file**. A single-file
  build omits the header search path, other source files, and required libraries.
- Stop an active debug session before rebuilding its executable. Debug builds
  use separate executables from the normal shell build.

See [README.md](README.md) for shell commands and runtime configuration.