[CmdletBinding()]
param(
    [string]$IdfPath = $env:IDF_PATH,
    [string]$IdfToolsPath = $env:IDF_TOOLS_PATH,
    [string]$OtaPublicKeyFile,
    [switch]$Verify
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'workspace.ps1')
Initialize-BuildEnvironment

if (-not $IdfPath) { $IdfPath = 'D:\esp\v6.1\esp-idf' }
if (-not $IdfToolsPath) { $IdfToolsPath = 'D:\esp-tools\tools' }

$IdfPath = (Resolve-Path -LiteralPath $IdfPath).Path
$IdfToolsPath = (Resolve-Path -LiteralPath $IdfToolsPath).Path
$idfPy = Join-Path $IdfPath 'tools/idf.py'
$constraints = Join-Path $IdfToolsPath 'espidf.constraints.v6.1.txt'
$virtualenv = $env:IDF_PYTHON_ENV_PATH
if (-not $virtualenv) {
    $virtualenv = Join-Path $IdfToolsPath 'python/v6.1-d/venv'
    if (-not (Test-Path -LiteralPath $virtualenv -PathType Container)) {
        $virtualenv = Join-Path $IdfToolsPath 'python/v6.1/venv'
    }
}
$pythonBin = Join-Path $virtualenv 'Scripts'
$python = Join-Path $pythonBin 'python.exe'
foreach ($required in @($idfPy, $constraints, $python)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "ESP-IDF 6.1 prerequisite missing: $required"
    }
}

$toolBins = @(
    (Join-Path $IdfToolsPath 'cmake/4.0.3/bin')
    (Join-Path $IdfToolsPath 'ninja/1.12.1')
    (Join-Path $IdfToolsPath 'xtensa-esp-elf/esp-15.2.0_20251204/xtensa-esp-elf/bin')
    $pythonBin
)
$env:PATH = ($toolBins + $env:PATH) -join ';'
$env:IDF_PATH = $IdfPath
$env:IDF_PYTHON_ENV_PATH = $virtualenv
if (-not $env:ESP_ROM_ELF_DIR) {
    $env:ESP_ROM_ELF_DIR = Join-Path $IdfToolsPath 'esp-rom-elfs/20241011'
}
$env:ESP_IDF_VERSION = '6.1'
$env:IDF_VERSION = '6.1.0'
$env:IDF_TARGET = 'esp32s3'
$env:IDF_PY_BUILD_JOBS = '2'
$env:IDF_CCACHE_ENABLE = '0'
$env:CCACHE_DISABLE = '1'
$env:PYTHONUTF8 = '1'

$cache = Join-Path $WorkspaceRoot 'cache/esp-idf'
$env:APPDATA = Join-Path $cache 'appdata'
$env:LOCALAPPDATA = Join-Path $cache 'localappdata'
$env:XDG_CACHE_HOME = Join-Path $cache 'xdg'
$env:IDF_TOOLS_PATH = Join-Path $cache 'tools'
foreach ($directory in @($env:APPDATA, $env:LOCALAPPDATA, $env:XDG_CACHE_HOME, $env:IDF_TOOLS_PATH)) {
    Initialize-WorkspaceDirectory $directory
}
Copy-Item -LiteralPath $constraints -Destination $env:IDF_TOOLS_PATH -Force

$version = & $python $idfPy --version
if ($LASTEXITCODE -ne 0 -or ($version -join ' ') -notmatch '^ESP-IDF v?6\.1(?:\.0)?(?:[-+ ].*)?$') {
    throw "Expected ESP-IDF 6.1.0, found $($version -join ' ')"
}
Write-Host ($version -join ' ')

if ($OtaPublicKeyFile) {
    $publicKey = Get-Item -LiteralPath $OtaPublicKeyFile
    if ($publicKey.PSIsContainer) { throw "OTA public key must be a file: $OtaPublicKeyFile" }
    $OtaPublicKeyFile = $publicKey.FullName
}
$base = Join-Path $WorkspaceRoot 'build'
if ($Verify) { $base = Join-Path $base 'verify' }
$stage = Join-Path $base 'firmware-source'
foreach ($module in @('firmware', 'shared')) {
    Sync-BuildSource (Join-Path $ProjectRoot $module) (Join-Path $stage $module)
}
$providerStage = Join-Path $stage 'desktop/providers'
Initialize-WorkspaceDirectory $providerStage
foreach ($provider in 'copilot','kiro','grok','codebuddy','zcode','trae') {
    Copy-Item -LiteralPath (Join-Path $ProjectRoot "desktop/providers/$provider.lua") -Destination $providerStage -Force
}
$source = Join-Path $stage 'firmware'
$build = Join-Path $base 'firmware-build'
Initialize-WorkspaceDirectory $build

$sdkconfig = Join-Path $build 'sdkconfig'
$defaults = Join-Path $source 'sdkconfig.defaults'
$defaultsStamp = Join-Path $build 'sdkconfig.defaults.sha256'
$defaultsHash = (Get-FileHash -LiteralPath $defaults -Algorithm SHA256).Hash
$previousHash = ''
if (Test-Path -LiteralPath $defaultsStamp -PathType Leaf) {
    $previousHash = ([string](Get-Content -LiteralPath $defaultsStamp -Raw)).Trim()
}
if ($defaultsHash -ne $previousHash) {
    # This config is generated in the workspace. Recreate it to apply changed defaults.
    if (Test-Path -LiteralPath $sdkconfig -PathType Leaf) {
        Remove-Item -LiteralPath $sdkconfig -Force
    }
    Set-Content -LiteralPath $defaultsStamp -Value $defaultsHash -Encoding ascii
}

$idfArgs = @(
    '--no-hints', '-C', $source, '-B', $build,
    '-D', "SDKCONFIG=$sdkconfig",
    '-D', 'SDKCONFIG_DEFAULTS=sdkconfig.defaults',
    '-D', "MANAPOOL_OTA_PUBLIC_KEY_FILE=$OtaPublicKeyFile"
)
& $python $idfPy @idfArgs build
if ($LASTEXITCODE -ne 0) { throw "ESP-IDF build failed ($LASTEXITCODE)." }
Write-Output (Join-Path $build 'manapool.bin')
