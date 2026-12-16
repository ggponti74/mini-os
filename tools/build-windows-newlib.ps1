[CmdletBinding()]
param(
    [string]$ToolchainPath = (Join-Path "D:\\" "Windows\\i686-elf-15.2.0"),
    [int]$Jobs = 2
)

$ErrorActionPreference = "Stop"
$version = "4.4.0.20231231"
$archive = "newlib-$version.tar.gz"
$sha256 = "0c166a39e1bf0951dfafcd68949fe0e4b6d3658081d6282f39aeefc6310f2f13"
$repositoryRoot = Split-Path -Parent $PSScriptRoot
$buildRoot = Join-Path $repositoryRoot "build\\newlib"
$sourceRoot = Join-Path $buildRoot "newlib-$version"
$archivePath = Join-Path $buildRoot $archive
$bash = Get-Command bash.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
$cygpath = Get-Command cygpath.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
$make = Get-Command make.exe, mingw32-make.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
$compiler = Get-ChildItem -LiteralPath $ToolchainPath -Filter i686-elf-gcc.exe -File -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1

if (-not $bash -or -not $cygpath -or -not $make) {
    throw "A MinGW64/Git Bash environment with bash.exe, cygpath.exe, and GNU Make on PATH is required."
}
if (-not $compiler) {
    throw "i686-elf-gcc.exe was not found under $ToolchainPath."
}

$toolchainBin = Split-Path -Parent $compiler.FullName
$env:PATH = "$toolchainBin;$env:PATH"
New-Item -ItemType Directory -Force -Path $buildRoot | Out-Null

if (-not (Test-Path -LiteralPath $archivePath)) {
    Write-Host "Downloading Newlib $version..."
    Invoke-WebRequest -Uri "https://sourceware.org/pub/newlib/$archive" -OutFile $archivePath
}
$actual = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actual -ne $sha256) {
    throw "Newlib archive checksum mismatch. Expected $sha256; got $actual."
}

if (-not (Test-Path (Join-Path $sourceRoot "configure"))) {
    if (Test-Path $sourceRoot) { Remove-Item -LiteralPath $sourceRoot -Recurse -Force }
    & tar.exe -xzf $archivePath -C $buildRoot
    if ($LASTEXITCODE -ne 0) { throw "Failed to extract Newlib source archive." }
}

$script = Join-Path $PSScriptRoot "build-windows-newlib.sh"
$scriptUnix = (& $cygpath.Source -u $script).Trim()
$env:MINIOS_NEWLIB_SOURCE = $sourceRoot
$env:MINIOS_NEWLIB_PREFIX = $ToolchainPath
$env:MINIOS_NEWLIB_JOBS = "$Jobs"
try {
    & $bash.Source $scriptUnix
    if ($LASTEXITCODE -ne 0) { throw "Newlib build failed with exit code $LASTEXITCODE." }
}
finally {
    Remove-Item Env:MINIOS_NEWLIB_SOURCE -ErrorAction SilentlyContinue
    Remove-Item Env:MINIOS_NEWLIB_PREFIX -ErrorAction SilentlyContinue
    Remove-Item Env:MINIOS_NEWLIB_JOBS -ErrorAction SilentlyContinue
}

$headers = Join-Path $ToolchainPath "i686-elf\\include\\time.h"
$library = Join-Path $ToolchainPath "i686-elf\\lib\\libc.a"
if (-not (Test-Path $headers) -or -not (Test-Path $library)) {
    throw "Newlib installation completed without the expected time.h and libc.a."
}
Write-Host "Newlib $version installed for i686-elf at $ToolchainPath"
