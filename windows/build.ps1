param(
    [switch]$Test,
    [string]$Compiler = "gcc",
    [string]$BuildDirectory = "build"
)

# Builds the Windows frontend (gsh.exe, backed by PowerShell) and the standalone
# frontend (gsh-standalone.exe). Output goes to <repo>\build so the default
# config paths (..\..\gsh-config\shell.ini) keep working.
$ErrorActionPreference = "Stop"
$repo = Split-Path $PSScriptRoot -Parent
$windows = $PSScriptRoot
$build = Join-Path $repo $BuildDirectory
New-Item -ItemType Directory -Path $build -Force | Out-Null
$flags = @("-std=c11", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
           "-I", (Join-Path $repo "core\include"), "-I", (Join-Path $windows "src"))
$core = Join-Path $repo "core\src\core.c"
$tools = @((Join-Path $windows "src\win_files.c"), (Join-Path $windows "src\win_text.c"),
           (Join-Path $windows "src\win_complete.c"), (Join-Path $windows "src\win_powershell.c"))
& $Compiler @flags $core @tools (Join-Path $windows "src\win_main.c") -o (Join-Path $build "gsh.exe") -luser32 -ladvapi32 -lbcrypt
if ($LASTEXITCODE -ne 0) { throw "Shell compilation failed" }
Copy-Item -LiteralPath (Join-Path $windows "src\powershell-host.cs") -Destination $build

$portable = @(Get-ChildItem -Path (Join-Path $repo "core\src") -Filter *.c | ForEach-Object { $_.FullName })
& $Compiler @flags @portable (Join-Path $repo "standalone\src\main.c") -o (Join-Path $build "gsh-standalone.exe") -luser32 -ladvapi32
if ($LASTEXITCODE -ne 0) { throw "Standalone compilation failed" }

if ($Test) {
    $tests = Join-Path $windows "tests"
    & $Compiler @flags $core (Join-Path $repo "core\tests\test_core.c") -o (Join-Path $build "gsh-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Unit-test compilation failed" }
    & $Compiler @flags @portable (Join-Path $repo "core\tests\test_shell.c") -o (Join-Path $build "gsh-shell-tests.exe") -luser32 -ladvapi32
    if ($LASTEXITCODE -ne 0) { throw "Shell-test compilation failed" }
    & $Compiler @flags (Join-Path $tests "argv_probe.c") -o (Join-Path $build "argv-probe.exe")
    if ($LASTEXITCODE -ne 0) { throw "Argument probe compilation failed" }
    & $Compiler @flags $core (Join-Path $tests "test_console.c") -o (Join-Path $build "gsh-console-tests.exe") -luser32
    if ($LASTEXITCODE -ne 0) { throw "Console-test compilation failed" }
    & $Compiler @flags $core (Join-Path $windows "src\win_complete.c") (Join-Path $tests "test_completion.c") -o (Join-Path $build "gsh-completion-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Completion-test compilation failed" }
    & $Compiler @flags $core (Join-Path $windows "src\win_powershell.c") (Join-Path $tests "test_powershell.c") -o (Join-Path $build "gsh-powershell-tests.exe") -lbcrypt
    if ($LASTEXITCODE -ne 0) { throw "PowerShell-test compilation failed" }
    & (Join-Path $build "gsh-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Unit tests failed" }
    & (Join-Path $build "gsh-shell-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Shell unit tests failed" }
    & (Join-Path $build "gsh-completion-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Completion unit tests failed" }
    & (Join-Path $tests "integration.ps1") -Executable (Join-Path $build "gsh.exe")
    & (Join-Path $build "gsh-powershell-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Persistent PowerShell tests failed" }
    & (Join-Path $build "gsh-powershell-tests.exe") --missing
    if ($LASTEXITCODE -ne 0) { throw "Missing PowerShell tests failed" }
    & (Join-Path $build "gsh-powershell-tests.exe") --crash
    if ($LASTEXITCODE -ne 0) { throw "PowerShell failure tests failed" }
    & (Join-Path $build "gsh-console-tests.exe") (Join-Path $build "gsh.exe")
    if ($LASTEXITCODE -ne 0) { throw "Native console tests failed" }
    & (Join-Path $build "gsh-console-tests.exe") (Join-Path $build "gsh.exe") --window
    if ($LASTEXITCODE -ne 0) { throw "Own-window console tests failed" }
    & (Join-Path $build "gsh-console-tests.exe") (Join-Path $build "gsh.exe") --powershell
    if ($LASTEXITCODE -ne 0) { throw "Interactive PowerShell tests failed" }
    & (Join-Path $build "gsh-console-tests.exe") (Join-Path $build "gsh.exe") --powershell-window
    if ($LASTEXITCODE -ne 0) { throw "Own-window PowerShell tests failed" }
}
Write-Host "Built $build\gsh.exe and $build\gsh-standalone.exe"
