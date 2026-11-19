param(
    [Parameter(Mandatory = $true)]
    [string]$Executable
)

$ErrorActionPreference = "Stop"
$Executable = (Resolve-Path $Executable).Path
$probe = Join-Path (Split-Path $Executable) "argv-probe.exe"
$commandChecks = 0

function Check-Command {
        param([string]$Command, [int]$Expected, [string]$Match = "",
            [switch]$ReturnOutput)
        $script:commandChecks++
    # Windows PowerShell's native argument binder can drop embedded quotes.
    $quoted = [regex]::Replace($Command, '(\\*)"', '$1$1\"')
    $quoted = [regex]::Replace($quoted, '(\\+)$', '$1$1')
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = $Executable
    $start.Arguments = '--backend native -c "' + $quoted + '"'
    # .NET's current directory does not follow PowerShell's Set-Location.
    $start.WorkingDirectory = (Get-Location).Path
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $process = New-Object System.Diagnostics.Process
    $process.StartInfo = $start
    if (-not $process.Start()) { throw "Cannot start GSH" }
    $result = $process.StandardOutput.ReadToEnd()
    $errors = $process.StandardError.ReadToEnd()
    $process.WaitForExit()
    $status = $process.ExitCode
    $process.Dispose()
    if ($status -ne $Expected) {
        throw "Command '$Command': expected status $Expected, got $status. $errors"
    }
    if ($Match -and ($result -notmatch $Match)) {
        throw "Command '$Command': missing expected output '$Match'"
    }
    if ($ReturnOutput) { return $result }
}

Check-Command "help" 0 "native Windows C shell"
Check-Command "pwd" 0 ([regex]::Escape((Get-Location).Path))
Check-Command "exit 23" 23
Check-Command "exit 256" 2
Check-Command "gsh-command-that-does-not-exist-84d08b" 127
Check-Command "cd ." 0
Check-Command "cd . extra" 2
Check-Command "'unterminated" 2
Check-Command ("'" + $probe + "' 'two words' '' 'C:\tail\' 'a`"b'") 0 "argument round-trip OK"
Check-Command "cmd /c 'exit 37'" 37
Check-Command "cd -" 1
Check-Command "alias" 0 "ll='ls'"
Check-Command "alias ll" 0 "ll='ls'"
Check-Command "alias test='ls'" 0
Check-Command "alias test 'ls'" 0
Check-Command "alias missing" 1
Check-Command "alias empty=''" 2
Check-Command "alias 123bad=ls" 2
Check-Command "unalias missing" 1
Check-Command "unalias ll" 0
Check-Command "ls . extra" 2

$listingRoot = Join-Path ([IO.Path]::GetTempPath()) ("gsh-listing-" + [guid]::NewGuid().ToString('N'))
try {
    New-Item -ItemType Directory -Path $listingRoot | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $listingRoot 'folder with spaces') | Out-Null
    New-Item -ItemType File -Path (Join-Path $listingRoot 'listing-marker.txt') | Out-Null
    $listing = Check-Command "ls '$listingRoot'" 0 'listing-marker\.txt' -ReturnOutput
    if ($listing -notmatch 'folder with spaces/') { throw 'ls did not identify the directory' }
    $aliasedListing = Check-Command "ll '$listingRoot'" 0 -ReturnOutput
    if ($listing -ne $aliasedListing) { throw 'll and ls produced different listings' }
    Check-Command "ls '$listingRoot\folder with spaces'" 0
    Check-Command "ls '$listingRoot\listing-marker.txt'" 0 'listing-marker\.txt'
    Check-Command "ls '$listingRoot\missing'" 1
} finally {
    if (Test-Path $listingRoot) { Remove-Item -LiteralPath $listingRoot -Recurse -Force }
}

$filesRoot = Join-Path ([IO.Path]::GetTempPath()) ("gsh-files-" + [guid]::NewGuid().ToString('N'))
try {
    New-Item -ItemType Directory -Path $filesRoot | Out-Null
    Check-Command "mkdir -p '$filesRoot\source tree\nested'" 0
    Check-Command "mkdir -p '$filesRoot\source tree\nested'" 0
    Check-Command "mkdir '$filesRoot\source tree'" 1
    Check-Command "touch '$filesRoot\source tree\nested\file.txt'" 0
    $sourceFile = Join-Path $filesRoot 'source tree\nested\file.txt'
    [IO.File]::WriteAllText($sourceFile, 'content to preserve')
    Check-Command "touch '$sourceFile'" 0
    if ([IO.File]::ReadAllText($sourceFile) -ne 'content to preserve') { throw 'touch truncated a file' }
    Check-Command "cp '$sourceFile' '$filesRoot\copy.txt'" 0
    Check-Command "cp '$sourceFile' '$filesRoot\copy.txt'" 1
    if ([IO.File]::ReadAllText((Join-Path $filesRoot 'copy.txt')) -ne 'content to preserve') { throw 'cp changed file bytes' }
    Check-Command "cp '$filesRoot\source tree' '$filesRoot\copy tree'" 2
    Check-Command "cp -r '$filesRoot\source tree' '$filesRoot\copy tree'" 0
    if ([IO.File]::ReadAllText((Join-Path $filesRoot 'copy tree\nested\file.txt')) -ne 'content to preserve') {
        throw 'recursive cp did not preserve nested content'
    }
    Check-Command "cp -r '$filesRoot\source tree' '$filesRoot\source tree\child'" 1
    Check-Command "mv '$filesRoot\copy.txt' '$filesRoot\renamed.txt'" 0
    if (Test-Path (Join-Path $filesRoot 'copy.txt')) { throw 'mv left the old file' }
    Check-Command "mv '$filesRoot\renamed.txt' '$sourceFile'" 1
    Check-Command "mv '$filesRoot\copy tree' '$filesRoot\moved tree'" 0
    Check-Command "rm '$filesRoot\moved tree'" 1
    Check-Command "rmdir '$filesRoot\moved tree'" 1
    Check-Command "chmod -w '$filesRoot\renamed.txt'" 0
    if (-not ((Get-Item -LiteralPath (Join-Path $filesRoot 'renamed.txt')).Attributes -band [IO.FileAttributes]::ReadOnly)) {
        throw 'chmod -w did not set read-only'
    }
    Check-Command "rm '$filesRoot\renamed.txt'" 1
    Check-Command "chmod +w '$filesRoot\renamed.txt'" 0
    Check-Command "chmod read '$filesRoot\renamed.txt'" 0
    $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User
    $acl = Get-Acl -LiteralPath (Join-Path $filesRoot 'renamed.txt')
    $rules = $acl.GetAccessRules($true, $false, [Security.Principal.SecurityIdentifier])
    if (-not ($rules | Where-Object { $_.IdentityReference -eq $sid -and $_.AccessControlType -eq 'Allow' })) {
        throw 'chmod did not add a current-user ACL'
    }
    Check-Command "chmod full '$filesRoot\renamed.txt'" 0
    Check-Command "chmod write '$filesRoot\renamed.txt'" 0
    Check-Command "chmod nonsense '$filesRoot\renamed.txt'" 2
    Check-Command "rm '$filesRoot\renamed.txt'" 0
    Check-Command "rm -r '$filesRoot\moved tree'" 0
    Check-Command "mkdir '$filesRoot\empty'" 0
    Check-Command "rmdir '$filesRoot\empty'" 0
    Check-Command "rm '$filesRoot\missing'" 1
    Check-Command "touch '$filesRoot\missing-parent\file'" 1
    Check-Command "rm -r '.'" 1
    Check-Command "rm -r '$([IO.Path]::GetPathRoot($filesRoot))'" 1
    Check-Command "rm -r '$filesRoot\*'" 1
    Check-Command "rm -f '$sourceFile'" 2
    Check-Command "edit '$sourceFile'" 1
    Check-Command "less '$sourceFile'" 1
    Check-Command "rm -r '$filesRoot\source tree'" 0
    if (Test-Path (Join-Path $filesRoot 'source tree')) { throw 'recursive rm left its target' }
    Check-Command "mkdir '$filesRoot\link target'" 0
    Check-Command "touch '$filesRoot\link target\keep.txt'" 0
    Check-Command "cmd /c 'mklink /J `"$filesRoot\junction`" `"$filesRoot\link target`"'" 0
    Check-Command "cp -r '$filesRoot\junction' '$filesRoot\junction copy'" 1
    Check-Command "rm -r '$filesRoot\junction\keep.txt'" 1
    Check-Command "rm -r '$filesRoot\junction'" 0
    if (-not (Test-Path (Join-Path $filesRoot 'link target\keep.txt'))) { throw 'rm followed a junction' }
    Check-Command "mkdir '$filesRoot\linked tree'" 0
    Check-Command "cmd /c 'mklink /J `"$filesRoot\linked tree\nested link`" `"$filesRoot\link target`"'" 0
    Check-Command "rm -r '$filesRoot\linked tree'" 0
    if (-not (Test-Path (Join-Path $filesRoot 'link target\keep.txt'))) { throw 'recursive rm followed a nested junction' }
} finally {
    if (Test-Path $filesRoot) { Remove-Item -LiteralPath $filesRoot -Recurse -Force }
}
Write-Host "PASS: $commandChecks command integration checks"
