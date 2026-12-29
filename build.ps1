# Builds the plugin: pwsh -NoProfile -File build.ps1 [-Measure] [-Test]. Paths come from local-env.cmake.
# -Measure: with the instruments of src/measure.cpp (never released). -Test: also builds and runs the offline tests.
param([switch]$Measure, [switch]$Test)
$ErrorActionPreference = 'Stop'
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64' | Out-Null
$dir = Join-Path $PSScriptRoot ($Measure ? 'build/measure' : 'build/release')
cmake --preset release -S $PSScriptRoot -B $dir "-DMEASURE=$($Measure ? 'ON' : 'OFF')" "-DMPNG_TESTS=$($Test ? 'ON' : 'OFF')"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $dir
if ($LASTEXITCODE -or -not $Test) { exit $LASTEXITCODE }
ctest --test-dir $dir --output-on-failure
exit $LASTEXITCODE
