[CmdletBinding()]
param([string]$Cmake = 'cmake.exe')

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../../tools/build/workspace.ps1')
Initialize-BuildEnvironment

$cmake = (Get-Command -Name $Cmake -CommandType Application -ErrorAction Stop).Source
$ctest = Join-Path (Split-Path -Parent $cmake) 'ctest.exe'
$build = Join-Path $WorkspaceRoot 'build/bootloader-flash-capacity-host'
Initialize-WorkspaceDirectory $build

& $cmake -S $PSScriptRoot -B $build -G 'Visual Studio 17 2022' -A x64
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $cmake --build $build --config Debug --parallel 2
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $ctest --test-dir $build -C Debug --output-on-failure
exit $LASTEXITCODE
