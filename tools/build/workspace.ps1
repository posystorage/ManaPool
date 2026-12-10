$ProjectRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../..')).Path
$WorkspaceRoot = Join-Path $ProjectRoot 'workspace'

function Initialize-WorkspaceDirectory([string]$Path) {
    $fullPath = [IO.Path]::GetFullPath($Path)
    if ($fullPath -ne $WorkspaceRoot -and
        -not $fullPath.StartsWith($WorkspaceRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw "Build directory is outside workspace: $fullPath"
    }
    if ($fullPath -ne $WorkspaceRoot) {
        Initialize-WorkspaceDirectory (Split-Path -Parent $fullPath)
    }
    if (-not (Test-Path -LiteralPath $fullPath)) {
        New-Item -ItemType Directory -Path $fullPath | Out-Null
    }
    $item = Get-Item -LiteralPath $fullPath -Force
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected an ordinary directory: $fullPath"
    }
}

function Initialize-BuildEnvironment {
    $env:TEMP = Join-Path $WorkspaceRoot 'tmp'
    Initialize-WorkspaceDirectory $env:TEMP
    $env:TMP = $env:TEMP
    $env:TMPDIR = $env:TEMP
    $env:PYTHONPYCACHEPREFIX = Join-Path $WorkspaceRoot 'cache/python'
    $env:PYTHONDONTWRITEBYTECODE = '1'
    $env:CMAKE_BUILD_PARALLEL_LEVEL = '2'
}

function Sync-BuildSource([string]$Source, [string]$Destination) {
    Initialize-WorkspaceDirectory $Destination
    # Keep generated dependencies in the build copy and remove stale source files.
    $options = @('/E', '/PURGE', '/XJ', '/R:1', '/W:1', '/NFL', '/NDL', '/NJH', '/NJS', '/NP',
        '/XD', '.git', 'node_modules', 'dist', 'target', 'managed_components', 'build*',
        '__pycache__', 'test-results', 'gen', '/XF', 'sdkconfig', 'sdkconfig.old')
    & robocopy.exe $Source $Destination @options
    $result = $LASTEXITCODE
    if ($result -ge 8) {
        throw "Could not sync $Source (robocopy exit code $result)."
    }
}
