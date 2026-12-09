# --==:: N Language. ::==--
# Module: N -> Build -> Windows

param(
    [ValidateSet("debug", "release")]
    [string]$Config = "debug",
    [ValidateSet("x64", "arm64")]
    [string]$Arch = $(if ($env:PROCESSOR_ARCHITECTURE -eq "ARM64" -or
                        $env:PROCESSOR_ARCHITEW6432 -eq "ARM64") { "arm64" } else { "x64" }),
    [switch]$Test
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

function Find-Llvm {
    $candidates = @()
    if ($env:NLANG_LLVM_ROOT) { $candidates += $env:NLANG_LLVM_ROOT }
    $candidates += "C:\Program Files\LLVM"
    $candidates += "C:\Program Files (x86)\LLVM"
    $llvmConfig = Get-Command llvm-config -ErrorAction SilentlyContinue
    if ($llvmConfig) {
        $candidates += (Split-Path (Split-Path $llvmConfig.Source -Parent) -Parent)
    }
    foreach ($candidate in $candidates) {
        if ((Test-Path (Join-Path $candidate "lib\LLVM-C.lib")) -and
            (Test-Path (Join-Path $candidate "bin\LLVM-C.dll"))) {
            return $candidate
        }
    }
    return $null
}

function Ask-Download {
    param([string]$Message)
    try {
        Add-Type -AssemblyName System.Windows.Forms
        $answer = [System.Windows.Forms.MessageBox]::Show(
            $Message, "nlang build",
            [System.Windows.Forms.MessageBoxButtons]::YesNo,
            [System.Windows.Forms.MessageBoxIcon]::Question)
        return $answer -eq [System.Windows.Forms.DialogResult]::Yes
    } catch {
        $reply = Read-Host "$Message [y/N]"
        return $reply -match '^(y|yes)$'
    }
}

function Ask-LlvmPath {
    try {
        Add-Type -AssemblyName System.Windows.Forms
        $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
        $dialog.Description = "Select the LLVM installation (contains bin\LLVM-C.dll and lib\LLVM-C.lib)"
        if ($dialog.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
            return $dialog.SelectedPath
        }
        return $null
    } catch {
        return Read-Host "Path to the LLVM installation"
    }
}

$llvm = Find-Llvm
if (-not $llvm) {
    $download = Ask-Download "LLVM-C was not found on this system.`n`nDownload LLVM from the official site? (No - pick an existing installation)"
    if ($download) {
        Start-Process "https://github.com/llvm/llvm-project/releases"
        Write-Host "Install LLVM, then run this script again."
        exit 0
    }
    $llvm = Ask-LlvmPath
    if (-not $llvm) {
        Write-Error "LLVM is required to build nlang."
        exit 1
    }
}

$preset = if ($Arch -eq "arm64") { "windows-arm64-$Config" } else { $Config }
cmake --preset $preset "-DNLANG_LLVM_ROOT=$llvm"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --build --preset $preset
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Test) {
    ctest --preset $preset
    exit $LASTEXITCODE
}
