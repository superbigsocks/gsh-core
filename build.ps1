param(
    [switch]$Test,
    [string]$Compiler = "gcc",
    [string]$BuildDirectory = "build"
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$build = Join-Path $root $BuildDirectory
New-Item -ItemType Directory -Path $build -Force | Out-Null
$flags = @("-std=c11", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
           "-I", (Join-Path $root "src"))
$core = Join-Path $root "src\core.c"
$tools = @((Join-Path $root "src\win_files.c"), (Join-Path $root "src\win_text.c"),
           (Join-Path $root "src\win_complete.c"), (Join-Path $root "src\win_powershell.c"))
& $Compiler @flags $core @tools (Join-Path $root "src\win_main.c") -o (Join-Path $build "gsh.exe") -luser32 -ladvapi32 -lbcrypt
if ($LASTEXITCODE -ne 0) { throw "Shell compilation failed" }
Copy-Item -LiteralPath (Join-Path $root "src\powershell-host.cs") -Destination $build
if ($Test) {
    & $Compiler @flags $core (Join-Path $root "tests\test_core.c") -o (Join-Path $build "gsh-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Unit-test compilation failed" }
    & $Compiler @flags (Join-Path $root "tests\argv_probe.c") -o (Join-Path $build "argv-probe.exe")
    if ($LASTEXITCODE -ne 0) { throw "Argument probe compilation failed" }
    & $Compiler @flags $core (Join-Path $root "tests\test_console.c") -o (Join-Path $build "gsh-console-tests.exe") -luser32
    if ($LASTEXITCODE -ne 0) { throw "Console-test compilation failed" }
    & $Compiler @flags $core (Join-Path $root "src\win_complete.c") (Join-Path $root "tests\test_completion.c") -o (Join-Path $build "gsh-completion-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Completion-test compilation failed" }
    & $Compiler @flags $core (Join-Path $root "src\win_powershell.c") (Join-Path $root "tests\test_powershell.c") -o (Join-Path $build "gsh-powershell-tests.exe") -lbcrypt
    if ($LASTEXITCODE -ne 0) { throw "PowerShell-test compilation failed" }
    & (Join-Path $build "gsh-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Unit tests failed" }
    & (Join-Path $build "gsh-completion-tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "Completion unit tests failed" }
    & (Join-Path $root "tests\integration.ps1") -Executable (Join-Path $build "gsh.exe")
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
Write-Host "Built $build\gsh.exe"
