# The packager fills in the checked hashes and writes UTF-8 with a BOM for Windows PowerShell.
[CmdletBinding()]
param([switch]$CheckOnly)

function Test-ManaPoolFiles {
    param([string]$Directory)

    $image = Join-Path $Directory 'ManaPool-initialization.hex'
    $tool = Join-Path $Directory 'esptool.exe'
    foreach ($path in @($image, $tool)) {
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            throw '缺少固件或烧录工具。请先对 ZIP 选择「全部提取」，再双击解压目录中的启动脚本。'
        }
    }
    if ((Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash -ne '@HEX_SHA256@' -or
        (Get-FileHash -LiteralPath $tool -Algorithm SHA256).Hash -ne '@ESPTOOL_SHA256@') {
        throw '固件或烧录工具校验失败。请重新下载并完整解压同一份 ZIP。'
    }
}

function Get-ManaPoolTarget {
    # USB CDC devices are not always listed by Win32_SerialPort.
    $ports = @(Get-CimInstance -ClassName Win32_PnPEntity -Filter "PNPClass = 'Ports' AND ConfigManagerErrorCode = 0" |
        Where-Object { $_.DeviceID -match '^USB\\VID_303A&PID_1001[&\\]' })
    if ($ports.Count -eq 0) {
        throw '未找到 ESP 原生 USB 下载串口。检查数据线，松开 RIGHT，按住 LEFT 短按复位键，再松开 LEFT 后重试。'
    }
    if ($ports.Count -gt 1) {
        throw '找到多个 ESP 原生 USB 串口。请仅连接要初始化的那一台设备。'
    }
    if ($ports[0].Name -notmatch '\b(COM[1-9][0-9]*)\b') {
        throw '无法识别下载串口号。请在设备管理器中检查 USB 串行设备。'
    }
    return $Matches[1].ToUpperInvariant()
}

function Invoke-ManaPoolTool {
    param([string[]]$Arguments, [Parameter(Mandatory)][string]$Directory)
    $tool = Join-Path $Directory 'esptool.exe'
    if ($Arguments -contains 'flash-id') {
        $result = & $tool @Arguments
        if ($LASTEXITCODE -ne 0) {
            throw '读取芯片信息失败。请关闭占用串口的软件，重新进入下载模式后重试。'
        }
        return ($result -join [Environment]::NewLine)
    }
    # esptool splits Intel HEX into temporary .bin files with delete=False.
    # Confine them to this invocation and remove only those generated files.
    $scratch = [IO.Directory]::CreateDirectory((Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString('N'))))
    $original = @($env:TEMP, $env:TMP, $env:TMPDIR)
    try {
        $env:TEMP = $env:TMP = $env:TMPDIR = $scratch.FullName
        # The bundled tool may use a legacy Windows code page when printing paths.
        # Run in the verified directory and pass only ASCII file names.
        Push-Location -LiteralPath $Directory -ErrorAction Stop
        try {
            & $tool @Arguments
            $status = $LASTEXITCODE
        } finally {
            Pop-Location
        }
    } finally {
        $env:TEMP, $env:TMP, $env:TMPDIR = $original
        foreach ($file in $scratch.GetFiles('*.bin')) { $file.Delete() }
        if (-not $scratch.GetFileSystemInfos().Length) { $scratch.Delete() }
    }
    if ($status -ne 0) {
        if ($Arguments -contains 'merge-bin') { throw '离线 HEX 转换失败。' }
        $operation = if ($Arguments -contains 'verify-flash') { '回读校验' } else { '写入' }
        throw "${operation}失败，请检查 USB 连接和供电，重新进入下载模式后重试。"
    }
}

function Start-ManaPoolFlash {
    param([string]$Directory, [switch]$CheckOnly)
    $ErrorActionPreference = 'Stop'
    Write-Host 'ManaPool  ESP32-S3  |  首次初始化  |  固件 @FIRMWARE_VERSION@'
    Write-Host '正在校验合并固件和烧录工具…'
    Test-ManaPoolFiles -Directory $Directory
    if ($CheckOnly) {
        Write-Host '文件校验通过。未访问串口。'
        return
    }

    Write-Host '仅用于新板或整机恢复。日常升级请用上位机「设备维护」安装单独下载的 app.bin。'
    Write-Host '只连接目标设备。松开 RIGHT，按住 LEFT，短按复位键，再松开 LEFT。'
    $port = Get-ManaPoolTarget
    Write-Host "正在检测 $port 的芯片和 Flash 容量…"
    $common = @('--port', $port, '--baud', '460800', '--before', 'no-reset')
    $probe = @('--chip', 'auto') + $common + @('--after', 'no-reset', '--no-stub', 'flash-id')
    $result = Invoke-ManaPoolTool -Directory $Directory -Arguments $probe
    if ($result -notmatch "(?m)^\s*Connected to ESP32-S3 on ${port}:\s*$" -or
        $result -match 'Secure Download Mode') {
        throw '无法确认目标为正常下载模式的 ESP32-S3。未擦写。'
    }
    if ($result -notmatch '(?m)^\s*Detected flash size:\s*(16|32)MB\s*$') {
        throw '无法确认 Flash 容量为 16 或 32 MiB。未擦写。'
    }

    Write-Host "目标设备  $port  |  ESP32-S3  |  Flash $($Matches[1]) MiB"
    Write-Host '请确认这是 ManaPool 主板，且已装好 R21（0 Ω）。' -ForegroundColor Yellow
    Write-Host '整片擦除将清空设备上的账号、Wi-Fi 和配对密钥。旧设备请先在上位机取回续期凭据。' -ForegroundColor Yellow
    $answer = Read-Host '确认整片擦除并写入？输入 Y 后按回车继续，直接回车取消'
    if ($answer -ne 'Y') {
        Write-Host '已取消，未擦写。'
        return
    }

    Test-ManaPoolFiles -Directory $Directory
    if ((Get-ManaPoolTarget) -ne $port) {
        throw '检测到下载串口变化，已停止。未擦写。'
    }
    $commands = @('--chip', 'esp32s3') + $common + @('--after')
    $images = @('--flash-mode', 'keep', '--flash-freq', 'keep', '--flash-size', 'keep',
        '0x0', 'ManaPool-initialization.hex')
    Write-Host '正在擦除并写入。请保持供电，不要拔线。'
    Invoke-ManaPoolTool -Directory $Directory -Arguments ($commands + @('no-reset', 'write-flash', '--erase-all') + $images)
    Write-Host '正在按固件内的地址回读校验…'
    Invoke-ManaPoolTool -Directory $Directory -Arguments ($commands + @('watchdog-reset', 'verify-flash') + $images)
    Write-Host '初始化及回读校验成功。如果未进入 ManaPool 主页，请松开 LEFT 后按复位键。' -ForegroundColor Green
}

if ($MyInvocation.InvocationName -ne '.') {
    $ErrorActionPreference = 'Stop'
    $env:NO_COLOR = '1'
    $env:PYTHONUTF8 = '1'
    try {
        Start-ManaPoolFlash -Directory $PSScriptRoot -CheckOnly:$CheckOnly
    } catch {
        Write-Host "初始化未完成。$($_.Exception.Message)" -ForegroundColor Red
        exit 1
    }
}
