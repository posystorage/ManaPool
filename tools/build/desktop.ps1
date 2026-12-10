[CmdletBinding()]
param([switch]$Install, [switch]$Check, [switch]$Test)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'desktop-env.ps1') -Install:$Install

if (-not $Check) {
    $desktopExe = [IO.Path]::GetFullPath((Join-Path $env:CARGO_TARGET_DIR 'release/manapool.exe'))
    $running = Get-Process -Name manapool -ErrorAction SilentlyContinue |
        Where-Object Path -eq $desktopExe
    if ($running) { throw 'Close ManaPool before rebuilding it.' }
}

$vswhere = Join-Path (Get-Item 'env:ProgramFiles(x86)').Value 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsHome = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsHome) { throw 'Visual Studio with the x64 MSVC C++ tools is required.' }
$devShell = Join-Path $vsHome 'Common7/Tools/Microsoft.VisualStudio.DevShell.dll'
Import-Module $devShell
Enter-VsDevShell -VsInstallPath $vsHome -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'
$env:PATH = "$(Join-Path $vsHome 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin');$env:PATH"
Initialize-BuildEnvironment

$source = Join-Path $WorkspaceRoot 'build/desktop-source'
foreach ($module in @('desktop', 'shared', 'firmware')) {
    Sync-BuildSource (Join-Path $ProjectRoot $module) (Join-Path $source $module)
}
Initialize-WorkspaceDirectory $env:CARGO_TARGET_DIR
Push-Location (Join-Path $source 'desktop')
try {
    & $npm ci
    if ($LASTEXITCODE -ne 0) { throw "npm ci failed ($LASTEXITCODE)." }
    & $npm run build
    if ($LASTEXITCODE -ne 0) { throw "Frontend build failed ($LASTEXITCODE)." }
    $action = 'build'
    if ($Check) { $action = 'check' }
    $arguments = @('--locked', '--manifest-path', 'src-tauri/Cargo.toml', '--release', '--bin', 'manapool', '--features', 'custom-protocol')
    & $cargo $action @arguments
    if ($LASTEXITCODE -ne 0) { throw "Cargo $action failed ($LASTEXITCODE)." }
    if ($Test) {
        & $npm test
        if ($LASTEXITCODE -ne 0) { throw "Frontend tests failed ($LASTEXITCODE)." }
        & $cargo test @arguments
        if ($LASTEXITCODE -ne 0) { throw "Rust tests failed ($LASTEXITCODE)." }
        if ($env:AQM_OTA_TEST_PACKAGE) {
            $package = Resolve-Path -LiteralPath $env:AQM_OTA_TEST_PACKAGE -ErrorAction Stop
            $env:AQM_OTA_TEST_PACKAGE = $package.Path
            $testName = 'firmware_update::tests::validates_built_baseline_package'
            & $cargo test @arguments $testName -- --exact --ignored | Tee-Object -Variable packageTest
            if ($LASTEXITCODE -ne 0 -or ($packageTest -join [Environment]::NewLine) -notmatch '\b1 passed\b') {
                throw 'The generated OTA package did not pass the desktop parser test.'
            }
        }
    }
}
finally {
    Pop-Location
}
