param([switch]$Install)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'workspace.ps1')
Initialize-BuildEnvironment

$desktopTools = Join-Path $WorkspaceRoot 'tools'
$nodeFolder = 'node-v24.21.0-win-x64'
$nodeHome = Join-Path $desktopTools $nodeFolder
$env:npm_config_cache = Join-Path $WorkspaceRoot 'cache/npm'
$env:npm_config_update_notifier = 'false'
$env:PLAYWRIGHT_BROWSERS_PATH = Join-Path $WorkspaceRoot 'cache/playwright'
$env:CARGO_HOME = Join-Path $desktopTools 'cargo'
$env:RUSTUP_HOME = Join-Path $desktopTools 'rustup'
$env:RUSTUP_TOOLCHAIN = '1.90.0-x86_64-pc-windows-msvc'
$env:CARGO_TARGET_DIR = Join-Path $WorkspaceRoot 'build/desktop-target'
$env:CARGO_BUILD_JOBS = '2'
$rustup = Join-Path $env:CARGO_HOME 'bin/rustup.exe'
$rustBin = Join-Path $env:RUSTUP_HOME "toolchains/$env:RUSTUP_TOOLCHAIN/bin"
$cargo = Join-Path $rustBin 'cargo.exe'
$rustc = Join-Path $rustBin 'rustc.exe'
$npm = Join-Path $nodeHome 'npm.cmd'
$node = Join-Path $nodeHome 'node.exe'
$npmCli = Join-Path $nodeHome 'node_modules/npm/bin/npm-cli.js'

if ($Install -and (-not (Test-Path -LiteralPath $node) -or
        -not (Test-Path -LiteralPath $npm) -or -not (Test-Path -LiteralPath $npmCli))) {
    $downloads = Join-Path $WorkspaceRoot 'downloads'
    Initialize-WorkspaceDirectory $downloads
    Initialize-WorkspaceDirectory $nodeHome
    $nodeArchive = "$nodeFolder.zip"
    $nodeRelease = 'https://nodejs.org/dist/v24.21.0'
    $archive = Join-Path $downloads $nodeArchive
    $checksums = Join-Path $downloads 'node-SHASUMS256.txt'
    Invoke-WebRequest -UseBasicParsing "$nodeRelease/SHASUMS256.txt" -OutFile $checksums
    $entry = Get-Content -LiteralPath $checksums | Where-Object { ($_ -split '\s+')[-1] -eq $nodeArchive }
    if ($entry -notmatch '^[a-fA-F0-9]{64}\s') { throw 'Node.js archive checksum is missing.' }
    Invoke-WebRequest -UseBasicParsing "$nodeRelease/$nodeArchive" -OutFile $archive
    if ((Get-FileHash -LiteralPath $archive).Hash -ne ($entry -split '\s+')[0]) {
        throw 'Node.js archive checksum mismatch.'
    }
    Expand-Archive -LiteralPath $archive -DestinationPath $desktopTools -Force
}

if ($Install -and (-not (Test-Path -LiteralPath $cargo) -or
        -not (Test-Path -LiteralPath $rustc) -or -not (Test-Path -LiteralPath $rustup))) {
    Initialize-WorkspaceDirectory $env:CARGO_HOME
    Initialize-WorkspaceDirectory $env:RUSTUP_HOME
    if (-not (Test-Path -LiteralPath $rustup)) {
        $downloads = Join-Path $WorkspaceRoot 'downloads'
        Initialize-WorkspaceDirectory $downloads
        $installer = Join-Path $downloads 'rustup-init.exe'
        $rustupUrl = 'https://static.rust-lang.org/rustup/dist/x86_64-pc-windows-msvc/rustup-init.exe'
        $checksums = Join-Path $downloads 'rustup-init.exe.sha256'
        Invoke-WebRequest -UseBasicParsing "$rustupUrl.sha256" -OutFile $checksums
        $expected = ((Get-Content -LiteralPath $checksums -Raw).Trim() -split '\s+')[0]
        Invoke-WebRequest -UseBasicParsing $rustupUrl -OutFile $installer
        if ((Get-FileHash -LiteralPath $installer).Hash -ne $expected) {
            throw 'Rustup installer checksum mismatch.'
        }
        & $installer -y --no-modify-path --profile minimal --default-host x86_64-pc-windows-msvc --default-toolchain none
        if ($LASTEXITCODE -ne 0) { throw "Rustup installation failed ($LASTEXITCODE)." }
    }
    & $rustup toolchain install $env:RUSTUP_TOOLCHAIN --profile minimal --no-self-update
    if ($LASTEXITCODE -ne 0) { throw "Rust toolchain installation failed ($LASTEXITCODE)." }
}

foreach ($required in @($node, $npm, $npmCli, $cargo, $rustc, $rustup)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Missing $required. Run tools/build/desktop.ps1 -Install to restore the local tools."
    }
}
$env:PATH = "$nodeHome;$(Join-Path $env:CARGO_HOME 'bin');$env:PATH"
