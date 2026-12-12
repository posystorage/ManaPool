# Verify the final ZIP in an isolated directory. No serial or flash operations.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$ReleaseDirectory)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../build/workspace.ps1')
Initialize-BuildEnvironment
$zip = Join-Path $ReleaseDirectory 'ManaPool-initialization-windows-x64.zip'
$standalone = Join-Path $ReleaseDirectory 'ManaPool-initialization.hex'
$work = Join-Path $env:TEMP ('初始化测试 ' + [guid]::NewGuid().ToString('N'))
Initialize-WorkspaceDirectory $work
$env:PYTHONUTF8 = '1'

$allowed = @(
    'Flash-ManaPool.cmd', 'README.txt', 'files/flash.ps1', 'files/esptool.exe',
    'files/ManaPool-initialization.hex', 'third-party/esptool/LICENSE',
    'third-party/esptool/README.md', 'third-party/sources.txt',
    'third-party/esptool-5.7.0.tar.gz', 'third-party/esp-flasher-stub-2.0.0.tar.gz',
    'third-party/esptool-legacy-flasher-stub-1.11.1.tar.gz'
)
$archive = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $zip).Path)
try {
    if (Compare-Object -CaseSensitive $allowed $archive.Entries.FullName) {
        throw 'Unexpected file list in the Windows initialization ZIP'
    }
} finally {
    $archive.Dispose()
}
[IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path -LiteralPath $zip).Path, $work)
$cmd = Join-Path $work 'Flash-ManaPool.cmd'
$hex = Join-Path $work 'files/ManaPool-initialization.hex'
if ((Get-FileHash -LiteralPath $hex).Hash -ne (Get-FileHash -LiteralPath $standalone).Hash) {
    throw 'The standalone and packaged HEX files differ'
}

& $cmd --check
if ($LASTEXITCODE -ne 0) { throw 'Offline self-check failed' }

# Exercise the bundled standalone tool's real HEX address parser, including
# extraction of all sparse ranges. Never use a device command in this test.
. (Join-Path $work 'files/flash.ps1')
$filesDir = Join-Path $work 'files'
$copy = Join-Path $filesDir 'round-trip.hex'
$before = (Get-Location).Path
$toolArgs = @('--chip', 'esp32s3', 'merge-bin', '--format', 'hex', '--output', 'round-trip.hex', '0x0', 'ManaPool-initialization.hex')
$log = Invoke-ManaPoolTool -Directory $filesDir -Arguments $toolArgs
if ((Get-Location).Path -cne $before) { throw 'The flash tool did not restore the working directory' }
if (($log -join ' ') -match '[^\x00-\x7F]') { throw 'esptool printed a path that depends on the console code page' }
if ([IO.File]::ReadAllText($hex).Replace("`r`n", "`n") -cne [IO.File]::ReadAllText($copy).Replace("`r`n", "`n")) {
    throw 'esptool HEX round-trip failed'
}

foreach ($file in @($hex, (Join-Path $work 'files/esptool.exe'))) {
    $stream = [IO.File]::Open($file, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite)
    try {
        $first = $stream.ReadByte()
        $stream.Position = 0
        $stream.WriteByte($first -bxor 1)
    } finally {
        $stream.Dispose()
    }
    & $cmd --check
    if ($LASTEXITCODE -eq 0) { throw "Corrupted file accepted: $file" }
    $stream = [IO.File]::OpenWrite($file)
    try { $stream.WriteByte($first) } finally { $stream.Dispose() }
}
& $cmd --check
if ($LASTEXITCODE -ne 0) { throw 'Restored package self-check failed' }
Write-Host 'PASS: launcher, single merged image, offline tool, and corruption checks.'
