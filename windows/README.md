# GSH for Windows

The Windows frontend of GSH: a customizable Windows shell front end in C11. The supplied configuration uses
a persistent real PowerShell engine for commands, rather than reimplementing
cmdlets in C. Native C command mode remains available. No GUI framework or
terminal-emulator dependency is required.

## Layout

Keep the three independent repositories next to each other:

```text
gsh-shell\
  gsh-core\             C sources, build scripts, tests
    core\               portable code shared by every frontend
    windows\            this frontend (console UI + PowerShell backend)
    macos\              GSH for macOS (zsh backend)
    standalone\         GSH with only its own native built-ins
  gsh-customization\    Themes and screensaver presets
  gsh-config\           Runtime settings and optional icon assets
```

## Build and open

Install a Windows-native GCC toolchain (for example MSYS2 UCRT64) and put its
`bin` directory on PATH. From the root of this repository in PowerShell:

```powershell
.\windows\build.ps1 -Test
.\build\gsh.exe --window
```

The script also builds `build\gsh-standalone.exe` (see `..\standalone`).

`--window` starts a separate native console process and returns immediately.
Launching `build\gsh.exe` from Explorer also opens a console; without `--window`
from an existing terminal, it uses that terminal. The window can be renamed by
editing `title` in the config and running `reload`. Set `icon_file` to a `.ico`
file later; no rebuilding is needed.

**Console host limitation:** Windows chooses the host for new consoles. For
direct window-icon control and reliable RGB console-palette changes, select
**Windows Console Host** as the Windows default terminal application. Windows
Terminal may control its own tab title, application icon and color scheme;
GSH cannot replace that application's icon. This is a console shell, not a
custom graphical terminal emulator.

Alternative with CMake and MSVC or MinGW, from the repository root:

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The default configuration is `..\..\gsh-config\shell.ini`, relative to the
executable in `gsh-core\build`. For a different installation layout:

```powershell
.\build\gsh.exe --window --config 'C:\my-settings\shell.ini'
```

## PowerShell command engine

The supplied `gsh-config\shell.ini` selects `execution_backend=powershell`.
GSH keeps the window appearance, prompt editing, history, screensaver and custom
tools, while PowerShell handles ordinary command lines verbatim. Cmdlets,
installed executables, modules, scripts, pipelines, redirection, variables,
functions, aliases and provider navigation do not need C registrations.

One PowerShell process/runspace lives for the GSH session, so variables,
functions, loaded modules, environment changes and locations survive between
commands. The filesystem location is synchronized back to GSH for its editor
and other native tools. In a non-filesystem provider (for example `HKCU:\`),
native tools use PowerShell's last filesystem location.

The host defaults to Windows PowerShell (`powershell.exe`), which ships with
Windows. Set `powershell_executable=pwsh.exe` or an executable path to choose an
installed PowerShell 7 engine instead; language/cmdlet availability follows the
selected version and installed modules. Profiles are opt-in with
`powershell_profile=1`. GSH does not change execution policy or elevate commands.
The host is a small C# adapter compiled once at startup by PowerShell's built-in
`Add-Type`; distribute **`powershell-host.cs` alongside `gsh.exe`**.

Examples inside GSH in PowerShell mode:

```powershell
Get-ChildItem | Where-Object Length -gt 1024
New-Item -ItemType Directory -Path demo
Set-Content .\demo\notes.txt 'hello'
Copy-Item .\demo .\backup -Recurse
Remove-Item .\backup -Recurse
$name = 'GSH'
$env:MY_SETTING = 'kept for this session'
function hello { "Hello from $name" }
hello
ll -Force
Set-Alias ll Get-Location
gsh alias browse='Get-ChildItem -Force'
browse | Select-Object Name
gsh reload
gsh help
```

`ll` is initialized as a normal PowerShell alias for `Get-ChildItem` before
profiles load. Replace it with `Set-Alias`, or add functions and argument-bearing
aliases in your profile. Bare `alias` means PowerShell's `Get-Alias`; use
**`gsh alias`** / **`gsh unalias`** for the original GSH first-word text macros.
GSH macros preserve the rest of the PowerShell line, including pipelines.
They expand only the first command word; use PowerShell aliases/functions for
names needed elsewhere in a script or pipeline.

`gsh <command>` explicitly selects a native GSH command/tool. Appearance and
utility shortcuts `theme`, `saver`, `reload`, `status`, `edit`, `vi`, `less`,
`unalias`, `gsh-help`, `gsh-clear`, and `exit` are also reserved at the prompt.
Use `Get-Help`/`help` for PowerShell help, not GSH help. Native file commands such
as `touch`/`chmod` are available as `gsh touch`/`gsh chmod`; bare names use
PowerShell resolution. These standalone GSH commands retain GSH quoting rules
(single-quoted Windows paths are easiest), not PowerShell expression evaluation.

Tab completion for ordinary PowerShell input uses the same persistent engine:
command names, parameters, variables, paths, providers and registered argument
completers can participate. Tab lists ambiguous choices and extends a common
prefix; repeated Tab/Shift+Tab cycles them. A completed directory can be entered
or completed further. `cd<Tab>` requests directory choices without needing a
space first. GSH-native commands retain native path completion.

This is a custom front end, **not an identical copy of the PowerShell CLI**.
Input is one submitted line (up to 4095 bytes); incomplete multiline syntax is
reported as a parser error instead of opening a continuation prompt. PSReadLine,
nested/debugger prompts and a custom PowerShell `prompt` function are not the
GSH line editor. The hosted pipeline's bookkeeping can change `$?` between
commands; use GSH `status` for the preceding submission's status and
`$LASTEXITCODE` for the last native program's code. Internal variables prefixed
`__gsh` are reserved. `Read-Host`, native interactive programs and Ctrl+C command
cancellation use the real console. Missing/crashed backends report an error;
they are never silently replaced by native mode or restarted with lost state.

PowerShell syntax is not cmd.exe syntax: cmd-only internal commands and batch
semantics still require `cmd /c`, just as in ordinary PowerShell.

Backend, executable and profile settings require restarting GSH. A `reload`
that would change them is refused without replacing the live session. Themes,
icons, title, screensaver and history settings remain reloadable.
Configurations without `execution_backend` retain native mode for compatibility.
Override either configuration for one launch:

```powershell
.\build\gsh.exe --window --backend powershell
.\build\gsh.exe --window --backend native
```

## Native command mode (legacy)

The following command syntax, filesystem safeguards and quoting rules describe
`execution_backend=native`, or explicit `gsh <command>` calls in PowerShell mode.
They do **not** override PowerShell's file-operation semantics or safeguards.

`help`, `cd [path]`, `ls [path]`, `alias`, `unalias`, `pwd`, `clear`, `theme <file>`,
`saver [file]`, `reload`, `status`, and `exit [0-255]` are built in. No-argument
`cd` uses `USERPROFILE`. `cd -` switches to the previous directory and prints
its path; repeat it to toggle between the two directories. A failed directory
change leaves the previous-directory state intact.

File management is built in too:

| Command | Behavior |
| --- | --- |
| `mkdir [-p] paths` | Create directories; `-p` creates missing parents and accepts existing directories |
| `touch paths` | Create empty files or update access/write timestamps without truncating existing content |
| `cp [-r] source destination` | Copy a file, or a complete directory tree with `-r` |
| `mv source destination` | Move/rename a file or directory |
| `rm [-r] paths` | Delete files or empty directories; `-r` explicitly deletes a tree |
| `rmdir paths` | Delete empty directories only |
| `chmod read\|write\|full path` | Replace the current user's explicit allow ACL with read+execute, read+write+execute, or full control |
| `chmod -w path` / `chmod +w path` | Set/clear the Windows read-only attribute |

Copy/move never overwrite an existing destination. If the destination is an
existing directory, the source's basename is appended to it. Cross-volume moves
copy first and remove the source only after a successful copy; directory moves
within a volume use the Windows rename operation. Failed recursive operations
can leave partial results and report an error; they are not transactions.
There is no `rm -f`, implicit wildcard expansion, or automatic clearing of
read-only attributes. Use `--` or explicit `.\name` for names beginning with `-`.

Removal and moving refuse filesystem roots, the current directory, the home
directory, and their ancestors. These tools reject device/stream paths and
trailing-dot/space aliases. Recursive operations have a 128-level depth limit.
Copy refuses symbolic links/junctions rather than following them; removal deletes
a link itself without traversing its target. Paths through a linked ancestor are
refused. As with ordinary filesystem tools, do not concurrently rearrange a tree
while a recursive operation is running.

`chmod` uses **Windows ACL semantics**, not Unix numeric modes. It preserves
other principals' ACEs and existing inheritance; inherited/group permissions
can still grant more access than a current-user `read` entry. Directory entries
are inheritable by files and subdirectories. Use Windows' `icacls` explicitly
for other users, inheritance control, or more advanced ACL administration.
Read-only is a file attribute, not a replacement for an ACL, and setting it on
a directory does not prevent writes to that directory.

`ls` lists the current directory, or the supplied directory or file. Each entry
is printed on its own line, with `/` after directory names. `ll` is predefined
as an alias for `ls` on every launch and works from any directory, including
with an optional path argument. Unix listing flags are not implemented.

Use `alias` to list aliases, `alias name` to inspect one, and
`alias name='command arguments'` or `alias name 'command arguments'` to define
or replace one. `unalias name` removes it. Aliases apply to the first command
word and preserve any additional arguments. They work throughout the current
session, including after `cd` and `reload`; custom aliases are not saved to disk.
Names start with a letter or underscore and contain letters, digits,
underscores or hyphens. Up to 64 aliases are supported; expansion is limited to
16 levels to reject loops.

Other commands launch executable programs directly, inheriting the current
directory and environment. The shell waits for them and records their exit code.

Quote paths or arguments with spaces using single or double quotes. Inside
double quotes, `\"` represents a literal quote and `\\` represents a backslash;
single quotes preserve backslashes literally. Prefer single quotes for Windows
paths ending in a backslash. Empty quoted arguments are preserved. Use Left,
Right, Home, End, Backspace and Delete to edit. Ctrl+C cancels input; Ctrl+D on
an empty line exits.

**Path completion:** Tab after `cd` (even without a trailing space) lists
directory choices and extends their common prefix. Typing more characters and
pressing Tab narrows the choices; a unique match completes the path.
Repeated Tab cycles ambiguous matches, and Shift+Tab cycles backward. A Tab
after a uniquely completed directory searches inside it. Other commands complete
both file and directory arguments. Matching is case-insensitive, handles
quoted/spaced paths and retains arguments after the completed token. More than
2048 matches produces an error asking for a narrower prefix. This is path
completion, not command/PATH or wildcard completion.

## Built-in editor and pager (both modes)

`edit <file>` or `vi <file>` opens the small built-in text editor; a missing file
can be created on save. **`vi` is a command synonym, not Vim or vi emulation.**
Type to insert, use arrows/Home/End/PageUp/PageDown to navigate, and Backspace/
Delete to remove text. Ctrl+Home/End jumps to the beginning/end of the file.
Ctrl+S saves, Ctrl+Q quits (asking before discarding unsaved changes), and Ctrl+F
opens a case-sensitive search; Enter searches and Escape cancels the query.
There are no Vim modes, undo, selection, syntax highlighting or clipboard commands.

`less <file>` opens the built-in read-only pager, not the GNU less implementation.
Use arrows or `j`/`k`, PageUp/PageDown or `b`/Space, Home/End, `g`/`G` for the
beginning/end, `/` to search, `n` to repeat with wraparound, and `q`/Escape to quit.
Both tools use a separate console buffer, preserve the shell's screen, and pause
shell idle/screensaver handling until they close.

Text tools support files up to 16 MiB and use byte-oriented editing in the active
Windows code page. Binary/NUL-containing and UTF-16 files are rejected; UTF-8
bytes are retained, but multibyte characters are not edited as a single character.
Uniform LF/CRLF endings are retained; mixed endings normalize to CRLF on editing
and saving. Saving an unchanged existing file does not rewrite it. Tabs occupy
one editor cell displayed as `>`; long lines scroll horizontally.
The file must be a regular file, not a directory or link.

Saves write and flush a temporary file in the same directory, then use Windows'
file replacement/rename APIs. Existing files are checked against the loaded
bytes before replacement, and detected external edits or read-only files produce
an explicit save error instead of being overwritten. This is not an atomic
compare-and-swap against concurrent writers; close other editors before saving.

The mouse wheel scrolls output using the console host's scrollback and wheel
settings. GSH leaves mouse input to Windows Terminal or Windows Console Host at
the prompt; it captures mouse events only while a screensaver is active. Typing
returns to the active command line. Scrolling requires existing output history
and a nonzero scrollback limit in the host's settings.

Up recalls older commands; Down recalls newer commands and restores the draft
and its cursor position after the newest entry. History keeps the last 20 unique
commands for the current session by default. Re-running an exact, case-sensitive
match moves it to the newest position. Blank and canceled input is not saved;
submitted commands are retained even if execution fails. History is not written
to disk. Set `history_size` in `gsh-config\shell.ini` (0-1000; 0 disables history)
and run `reload` to apply it. Reducing the limit discards the oldest entries.

Examples inside GSH:

```text
cd 'C:\Program Files'
ls
ll 'C:\Windows'
cd -
alias where=pwd
where
alias browse='ls'
browse 'C:\Program Files'
unalias browse
mkdir -p 'projects\demo'
touch 'projects\demo\notes.txt'
edit 'projects\demo\notes.txt'
less 'projects\demo\notes.txt'
cp -r 'projects\demo' 'projects\backup'
mv 'projects\backup' 'projects\archive'
chmod -w 'projects\demo\notes.txt'
chmod +w 'projects\demo\notes.txt'
rm -r 'projects\archive'
theme 'C:\presets\amber.ini'
saver 'C:\presets\stars.ini'
saver
reload
cmd /c dir
powershell -NoProfile -Command 'Get-ChildItem | Select-Object Name'
```

**Native mode only** does **not** implement pipes, redirection,
variable expansion, wildcard expansion, command substitution, or job control.
Use `cmd /c` or `powershell -Command` explicitly
when those semantics are needed. `.bat` and `.cmd` files need `cmd /c`.
The frontend uses Windows ANSI console/file APIs and the active code page, not
full Unicode text editing. The input limit is 4095 bytes; native parsing is
limited to 127 arguments. Ordinary PowerShell arguments are parsed by PowerShell.

## Screensavers and themes

Ctrl+G or `saver` starts the selected screensaver. A key press or mouse click
dismisses it and is consumed instead of executing a command. The original
screen and partially typed input are retained in a separate console buffer.
Automatic activation measures keyboard inactivity **at the shell prompt**;
it never interrupts a running child program. `idle_seconds=0` disables only
automatic activation.

Theme files configure foreground/background RGB. Screensaver files select the
built-in `bounce` or `stars` animation and its parameters. Adding preset files
requires no C changes; adding a new animation engine does. Runtime `theme` and
`saver <file>` selections are session-only and paths are relative to the current
directory. `reload` reads the configured files and replaces those selections.
Colors apply to subsequent output and cleared screens, not arbitrary programs'
own color choices.

Configuration, theme and saver parsing is transactional: malformed settings do
not replace the previous in-memory state. Errors include file/line details where
available; unknown/duplicate keys, oversized values and out-of-range numbers are
rejected. Changing settings does not execute code. Exiting normally restores the
host's original palette, title, icons and console input/output modes.

## Tests

`.\windows\build.ps1 -Test` compiles with warnings as errors, runs seven unit-test groups
(quoting, Windows argument serialization, paths, config, themes/errors,
screensavers, idle thresholds) plus the shared shell tests from `core\tests`,
and checks commands in separate shell processes.
Native console tests exercise both an existing console and `--window`, including
RGB palettes, title/icon loading, live reload, idle and shortcut activation,
wake-key consumption, input preservation, command history navigation and limits,
host-managed mouse input, screensaver mouse dismissal and normal-exit restoration.
They also check directory listing, previous-directory switching, and session-wide
aliases, including argument quoting, replacement, removal, and loop detection.
Additional completion unit tests cover quoting, directory filtering, case,
cycling and cursor-middle replacement. Filesystem integration tests verify
creation, timestamp preservation, copying/moving, ACLs, deletion and recursive
guards. Console tests exercise completion, editor save/discard/new files,
external-edit rejection and pager restoration in both launch modes.
`gsh -c 'command'` runs one command; redirected execution supports non-console
built-ins and external commands, while visual commands require a real console.
PowerShell tests also cover persistent variables/functions/aliases/environment,
native exit status, providers, pipelines, redirection, engine-backed completion,
interactive `Read-Host`, cancellation without losing state, backend failures,
and coexistence with GSH aliases, settings and editor tools. Both console launch
modes are exercised.

Manual console acceptance checks:

1. Open `gsh --window`, change `title` and `icon_file`, then run `reload`.
2. Set `idle_seconds=2`, reload, type half a command and wait. Press a key and
   confirm the original screen/line return without inserting that wake-up key.
3. Repeat with Ctrl+G and both presets, including a narrow/resized window.
4. Switch themes, run an external interactive program, then exit; verify the
   parent terminal's palette and input behavior are restored.

If an active GSH process locks `build\gsh.exe`, leave it running and build into a
sibling directory instead:

```powershell
.\windows\build.ps1 -Test -BuildDirectory build-next
.\build-next\gsh.exe --window
```

Close the old shell before running the default build to update `build\gsh.exe`.
