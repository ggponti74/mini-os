[CmdletBinding()]
param(
    [string]$ToolchainPath = (Join-Path "D:\" "Windows\i686-elf-15.2.0"),
    [ValidateSet("kernel", "image", "iso", "newlib", "newlib-smoke", "busybox")]
    [string]$Target = "kernel"
)

$ErrorActionPreference = "Stop"
$repositoryRoot = Split-Path -Parent $PSScriptRoot

$compiler = Get-ChildItem -LiteralPath $ToolchainPath -Filter "i686-elf-gcc.exe" -File -Recurse -ErrorAction SilentlyContinue |
    Select-Object -First 1
$objcopy = Get-ChildItem -LiteralPath $ToolchainPath -Filter "i686-elf-objcopy.exe" -File -Recurse -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (-not $compiler -or -not $objcopy) {
    throw "Portable i686-elf compiler not found. Run tools\setup-portable-toolchain.ps1 first."
}

$makeCommand = Get-Command make.exe, mingw32-make.exe -CommandType Application -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (-not $makeCommand) {
    throw "GNU Make is required. Add make.exe or mingw32-make.exe to PATH."
}

$compilerBin = Split-Path -Parent $compiler.FullName
$env:PATH = "$compilerBin;$env:PATH"

if ($Target -eq "newlib") {
    Push-Location $repositoryRoot
    try {
        & powershell.exe -ExecutionPolicy Bypass -File "tools\\build-windows-newlib.ps1" -ToolchainPath $ToolchainPath
        if ($LASTEXITCODE -ne 0) {
            throw "Newlib installation failed with exit code $LASTEXITCODE."
        }
    }
    finally {
        Pop-Location
    }
    return
}

$nasmCommand = Get-Command nasm.exe -CommandType Application -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (-not $nasmCommand) {
    throw "NASM is required. Add nasm.exe to PATH."
}

$nasmBin = Split-Path -Parent $nasmCommand.Source
$env:PATH = "$compilerBin;$nasmBin;$env:PATH"

Push-Location $repositoryRoot
try {
    if ($Target -eq "busybox") {
        $newlibHeaders = Join-Path $ToolchainPath "i686-elf\\include\\time.h"
        $newlibLibrary = Join-Path $ToolchainPath "i686-elf\\lib\\libc.a"
        if (-not (Test-Path $newlibHeaders) -or -not (Test-Path $newlibLibrary)) {
            throw "Newlib is not installed in $ToolchainPath. Run tools\\build-windows.ps1 -Target newlib first."
        }
        & powershell.exe -ExecutionPolicy Bypass -File "userland\ports\busybox\build.ps1" -RepositoryRoot $repositoryRoot
        if ($LASTEXITCODE -ne 0) {
            throw "BusyBox build failed with exit code $LASTEXITCODE."
        }
        & powershell.exe -ExecutionPolicy Bypass -File "build_initrd.ps1"
        if ($LASTEXITCODE -ne 0) {
            throw "Failed to refresh initrd.tar with BusyBox."
        }
        Write-Host "BusyBox added to initrd.tar. Build the ISO with make iso."
        return
    }

    $makeArguments = @(
        "CC=i686-elf-gcc",
        "OBJCOPY=i686-elf-objcopy",
        "NEWLIB_CC=i686-elf-gcc",
        "NEWLIB_OBJCOPY=i686-elf-objcopy",
        "NASM=nasm",
        "WIN_CFLAGS=",
        "WIN_LDFLAGS=",
        "WINDOWS_CROSS_BUILD=1"
    )
    if ($Target -eq "newlib-smoke") {
        $makeArguments += @("-C", "userland", "newlib-smoke")
    } else {
        $makeArguments += $Target
    }

    & $makeCommand.Source @makeArguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Target build failed with exit code $LASTEXITCODE."
    }
}
finally {
    Pop-Location
}

switch ($Target) {
    "kernel" { Write-Host "Kernel built at $(Join-Path $repositoryRoot 'build\kernel.bin')" }
    "image" { Write-Host "Disk image created at $(Join-Path $repositoryRoot 'dist\mini-os.img')" }
    "iso" { Write-Host "ISO created at $(Join-Path $repositoryRoot 'dist\mini-os.iso')" }
    "newlib-smoke" {
        & (Join-Path $repositoryRoot "build_initrd.ps1")
        if ($LASTEXITCODE -ne 0) {
            throw "Failed to refresh initrd.tar with the Newlib smoke test."
        }
        Write-Host "Newlib smoke test added to initrd.tar. Run make iso to build the test ISO."
    }
}
