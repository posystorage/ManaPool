# Run with powershell.exe -NoProfile -NonInteractive -File tools/flash/tests/flash-windows.test.ps1
# Exercise the real orchestration with an empty directory and no executable or serial I/O.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../build/workspace.ps1')
Initialize-BuildEnvironment
$source = Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $PSScriptRoot '../flash-windows.ps1')
# Import only the functions under test. The real esptool launcher and entry point
# never enter this process, even if script invocation guards change.
foreach ($node in ([scriptblock]::Create($source)).Ast.EndBlock.Statements) {
    if ($node -is [Management.Automation.Language.FunctionDefinitionAst] -and
        $node.Name -in 'Start-ManaPoolFlash', 'Get-ManaPoolTarget') {
        . ([scriptblock]::Create($node.Extent.Text))
    }
}

$fixture = Join-Path $env:TEMP ("ManaPool test " + [guid]::NewGuid().ToString('N'))
$connection = @('--port', 'COM7', '--baud', '460800', '--before', 'no-reset', '--after')
$images = @(
    '--flash-mode', 'keep', '--flash-freq', 'keep', '--flash-size', 'keep',
    '0x0', 'ManaPool-initialization.hex'
)
$expectedCommands = @{
    'flash-id' = @('--chip', 'auto') + $connection + @('no-reset', '--no-stub', 'flash-id')
    'write-flash' = @('--chip', 'esp32s3') + $connection + @('no-reset', 'write-flash', '--erase-all') + $images
    'verify-flash' = @('--chip', 'esp32s3') + $connection + @('watchdog-reset', 'verify-flash') + $images
}

function Add-FlashEvent([string]$Step) {
    $script:mock.Events.Add($Step)
    if ($Step -eq $script:mock.FailureAt) { throw "Simulated failure at $Step" }
}

function Test-ManaPoolFiles {
    if ($script:mock.Events.Contains('confirm')) { Add-FlashEvent 'recheck' }
    else { Add-FlashEvent 'files' }
}

function Get-CimInstance {
    # Let the real port selector filter synthetic PnP records. Never query Windows.
    if ($script:mock.Events.Contains('confirm')) {
        Add-FlashEvent 'reconnect'
        $ports = @($script:mock.SecondPort)
    } else {
        Add-FlashEvent 'target'
        $ports = $script:mock.Ports
    }
    [pscustomobject]@{ DeviceID = 'USB\VID_303A&PID_10010\OTHER'; Name = 'Other (COM3)' }
    foreach ($port in $ports) {
        [pscustomobject]@{ DeviceID = "USB\VID_303A&PID_1001&MI_00\$port"; Name = "USB Serial ($port)" }
    }
}

function Read-Host {
    Add-FlashEvent 'confirm'
    return $script:mock.Answer
}

function Invoke-ManaPoolTool([string[]]$Arguments, [string]$Directory) {
    if ($Directory -cne $fixture) { throw 'The working directory must match the checked files' }
    $command = ($Arguments | Where-Object { $_ -in 'flash-id', 'write-flash', 'verify-flash' }) -join ','
    $script:mock.Calls[$command] = $Arguments
    Add-FlashEvent $command
    if ($command -eq 'flash-id') { return $script:mock.Probe }
}

function Assert-FlashCommand([string]$Name, [string[]]$Tokens) {
    $expected = $expectedCommands[$Name]
    if ($Tokens.Count -ne $expected.Count) { throw "$Name unexpected arguments ($Tokens)" }
    for ($i = 0; $i -lt $Tokens.Count; $i++) {
        if ($Tokens[$i] -cne $expected[$i]) {
            throw "$Name argument $i expected '$($expected[$i])', got '$($Tokens[$i])'"
        }
    }
}

function Invoke-FlashCase {
    param(
        [string]$Name, [string]$Expected, [string]$Chip = 'ESP32-S3', [string]$Port = 'COM7',
        [string]$Size = '16MB', [string]$Answer = 'Y', [string]$FailureAt,
        [string[]]$Ports = @('COM7'), [string]$SecondPort = 'COM7', [string]$Details = '',
        [switch]$CheckOnly, [switch]$Reject
    )
    $script:mock = @{
        Events = [Collections.Generic.List[string]]::new()
        Calls = @{}
        Probe = "esptool v5.7.0`r`nConnected to $Chip on ${Port}:`r`n$Details`r`nDetected flash size: $Size`r`n"
        Answer = $Answer
        Ports = $Ports
        SecondPort = $SecondPort
        FailureAt = $FailureAt
    }
    $failure = $null
    try {
        Start-ManaPoolFlash -Directory $fixture -CheckOnly:$CheckOnly 6>$null
    } catch {
        $failure = $_
    }
    $events = $script:mock.Events -join ' '
    if ($events -ne $Expected) { throw "$Name expected '$Expected', got '$events'. $failure" }
    if ($Reject -or $FailureAt) {
        if (-not $failure) { throw "$Name should have failed" }
    } elseif ($failure) {
        throw $failure
    }
    foreach ($command in $script:mock.Calls.Keys) {
        Assert-FlashCommand $command $script:mock.Calls[$command]
    }
    Write-Host "PASS $Name"
}

Initialize-WorkspaceDirectory $fixture
try {
    $probeSteps = 'files target flash-id'
    $confirmed = "$probeSteps confirm"
    $ready = "$confirmed recheck reconnect"
    $complete = "$ready write-flash verify-flash"
    Invoke-FlashCase 'offline preflight' 'files' -CheckOnly
    Invoke-FlashCase 'corrupt files' 'files' -FailureAt files
    Invoke-FlashCase 'no matching port' 'files target' -Ports @() -Reject
    Invoke-FlashCase 'multiple ports' 'files target' -Ports COM7,COM8 -Reject
    Invoke-FlashCase 'invalid port' 'files target' -Ports COM0 -Reject
    Invoke-FlashCase 'probe failed' $probeSteps -FailureAt flash-id
    Invoke-FlashCase 'wrong chip' $probeSteps -Chip 'ESP32-S2' -Reject
    Invoke-FlashCase 'secure mode' $probeSteps -Details 'Chip type: ESP32-S3 in Secure Download Mode' -Reject
    Invoke-FlashCase 'wrong port' $probeSteps -Port 'COM70' -Reject
    foreach ($size in '8MB', '64MB', 'Unknown', '16MB extra') {
        Invoke-FlashCase "unsupported capacity $size" $probeSteps -Size $size -Reject
    }
    Invoke-FlashCase 'cancelled' $confirmed -Answer 'N'
    Invoke-FlashCase 'empty confirmation' $confirmed -Answer ''
    Invoke-FlashCase 'files changed' "$confirmed recheck" -FailureAt recheck
    Invoke-FlashCase 'port changed' $ready -SecondPort COM8 -Reject
    Invoke-FlashCase 'device disconnected' $ready -FailureAt reconnect
    Invoke-FlashCase 'write failed' "$ready write-flash" -FailureAt write-flash
    Invoke-FlashCase 'verify failed' $complete -FailureAt verify-flash
    Invoke-FlashCase '16 MiB' $complete
    Invoke-FlashCase '32 MiB' $complete -Size '32MB'
} finally {
    [IO.Directory]::Delete($fixture)
}
