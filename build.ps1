# Builds CrowdLOD.dll on CommonLibSSE-NG v14.1.0 with MSVC v143 and Ninja. CommonLib and its vcpkg packages are built
# once into a cache shared by every worktree (default: CrowdLOD-cache beside the main checkout); the plugin builds in
# build\ of this worktree. With -Editor it also compiles scripts\CrowdLOD.psc. Prints one JSON line; logs go to
# build\logs.
param(
    # A CommonLibSSE-NG checkout at the pinned commit; needed only while the cache is missing.
    [string]$CommonLibRoot,
    # The cache folder; default CrowdLOD-cache beside the main checkout of this repository.
    [string]$CacheRoot,
    # An editor copy holding "Papyrus Compiler" and Data\Source\Scripts; without it the script is not compiled.
    [string]$Editor,
    # Another plugin's folder under this one (mods\<Name>, with its own CMakeLists.txt and <Name>.ini), built on the
    # same cache into its own build\.
    [string]$Project
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$commonLibCommit = '896f6d02e465576b6d044b36fd441835aa9c8bf6'
$triplet = 'x64-windows-static-md'
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$source = if ($Project) { Join-Path $root $Project } else { $root }
$name = if ($Project) { Split-Path -Leaf $source } else { 'CrowdLOD' }
$skyrimSE = if ($Project) { 'ON' } else { 'OFF' }  # the mods' cache flavour also runs on SE 1.5.97 and VR 1.4.15
$build = Join-Path $source 'build'
$logs = Join-Path $build 'logs'
New-Item -ItemType Directory -Force -Path $logs | Out-Null
$cmake = (Get-Command cmake -ErrorAction Stop).Source

function Invoke-Native([string]$What, [scriptblock]$Command) {
    $log = Join-Path $logs "$stamp-$What.log"
    & $Command *> $log
    if ($LASTEXITCODE -ne 0) { throw "$What failed (exit $LASTEXITCODE), log: $log" }
}

# Visual Studio 2022's x64 environment, unless this shell already has one (a Developer PowerShell). It sets
# VCPKG_ROOT to Visual Studio's own vcpkg, whose package hashes miss the binary cache: keep the caller's.
$vcpkgRoot = $env:VCPKG_ROOT
if (-not $env:VSINSTALLDIR) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -version '[17.0,18.0)' -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -latest -property installationPath
    if (-not $vs) { throw 'no Visual Studio 2022 with the x64 C++ tools' }
    cmd /c "`"$vs\Common7\Tools\VsDevCmd.bat`" -arch=amd64 -host_arch=amd64 -no_logo && set" 2>$null | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2]) }
    }
}
$ninja = Join-Path $env:VSINSTALLDIR 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'

# The cache folder is named by everything that shapes its contents, so it is never rebuilt in place.
if (-not $CacheRoot) {
    $common = (& git -C $root rev-parse --path-format=absolute --git-common-dir).Trim()
    $CacheRoot = Join-Path (Split-Path -Parent (Split-Path -Parent $common)) 'CrowdLOD-cache'
}
$inputs = @('vcpkg.json', 'vcpkg-configuration.json', 'deps\CMakeLists.txt') |
    ForEach-Object { (Get-Content -Raw -LiteralPath (Join-Path $root $_)) -replace "`r", '' }
$hash = [Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes(
    (@($commonLibCommit, $triplet, $env:VCToolsVersion, "ENABLE_SKYRIM_SE=$skyrimSE", "ENABLE_SKYRIM_VR=$skyrimSE") + $inputs) -join "`n"))
$deps = (Join-Path $CacheRoot ([Convert]::ToHexString($hash, 0, 8).ToLower())).Replace('\', '/')
$done = Join-Path $deps 'done'
if (-not (Test-Path $done)) {
    New-Item -ItemType Directory -Force -Path $deps | Out-Null
    # One writer per cache folder: a second build waits here, then finds it done. The lock ends with the process.
    while ($true) {
        try { $lock = [IO.File]::Open("$deps.lock", 'OpenOrCreate', 'ReadWrite', 'None'); break }
        catch [IO.IOException] { Start-Sleep -Seconds 2 }
    }
    try {
        if (-not (Test-Path $done)) {
            if (-not $CommonLibRoot) { throw "cache $deps is not built: pass -CommonLibRoot" }
            $head = (& git -C $CommonLibRoot rev-parse HEAD).Trim()
            if ($head -ne $commonLibCommit) { throw "CommonLibSSE-NG HEAD is $head, expected $commonLibCommit" }
            if (-not $vcpkgRoot) { throw 'VCPKG_ROOT is not set' }
            $env:VCPKG_ROOT = $vcpkgRoot
            $toolchain = Join-Path $vcpkgRoot 'scripts\buildsystems\vcpkg.cmake'
            Invoke-Native 'deps-configure' { & $cmake -S (Join-Path $root 'deps') -B "$deps/build" -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$toolchain" "-DVCPKG_TARGET_TRIPLET=$triplet" "-DVCPKG_MANIFEST_DIR=$root" "-DVCPKG_INSTALLED_DIR=$deps/vcpkg_installed" "-DCMAKE_INSTALL_PREFIX=$deps/commonlib" "-DCROWD_COMMONLIB_ROOT=$CommonLibRoot" "-DCROWD_SKYRIM_SE=$skyrimSE" }
            Invoke-Native 'deps-build' { & $cmake --build "$deps/build" --target install }
            Remove-Item -Recurse -Force -LiteralPath "$deps/build"  # 1.4 GB of objects; the install holds the library
            Set-Content -LiteralPath $done -Value $commonLibCommit
        }
    } finally { $lock.Dispose() }
}

# Configure this worktree once per cache folder (fresh: find_package keeps the old folder's paths otherwise); afterwards
# Ninja reruns CMake itself when CMakeLists.txt changes.
$cmakeCache = Join-Path $build 'CMakeCache.txt'
if (-not ((Test-Path $cmakeCache) -and ((Get-Content -LiteralPath $cmakeCache) -contains "CROWD_DEPS:PATH=$deps"))) {
    Invoke-Native 'configure' { & $cmake --fresh -S $source -B $build -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" -DCMAKE_BUILD_TYPE=Release "-DCROWD_DEPS:PATH=$deps" }
}
Invoke-Native 'build' { & $cmake --build $build }
$dll = Join-Path $build "$name.dll"
$pex = $null
if ($Editor) {
    $scripts = Join-Path $build 'Scripts'
    $vanilla = Join-Path $Editor 'Data\Source\Scripts'
    $psc = Join-Path $root 'scripts\CrowdLOD.psc'
    # The script's own folder first: an editor's Source\Scripts may hold a stale copy.
    Invoke-Native 'papyrus' { & (Join-Path $Editor 'Papyrus Compiler\PapyrusCompiler.exe') $psc "-i=$(Split-Path -Parent $psc);$vanilla" "-o=$scripts" "-f=$(Join-Path $vanilla 'TESV_Papyrus_Flags.flg')" }
    $pex = Join-Path $scripts 'CrowdLOD.pex'
}
[pscustomobject]@{ target = $name; dll = $dll; sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $dll).Hash; pex = $pex;
    ini = (Join-Path $source "$name.ini"); commonlib_commit = $commonLibCommit; cache = $deps } | ConvertTo-Json -Compress
exit 0
