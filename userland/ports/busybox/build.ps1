[CmdletBinding()]
param(
    [string]$RepositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path,
    [string]$CompilerPrefix = "i686-elf-",
    [int]$Jobs = 2
)

$ErrorActionPreference = "Stop"

$version = "1.37.0"
$archiveName = "busybox-$version.tar.bz2"
$archiveHash = "3311dff32e746499f4df0d5df04d7eb396382d7e108bb9250e7b519b837043a4"
$buildRoot = Join-Path $RepositoryRoot "build"
$sourceRoot = Join-Path $buildRoot "busybox-$version"
$archivePath = Join-Path $buildRoot $archiveName
$configPath = Join-Path $PSScriptRoot "mini-os.config"
$startupSource = Join-Path $PSScriptRoot "busybox_start.S"
$startupObject = Join-Path $buildRoot "busybox_start.o"
$libsysSource = Join-Path $RepositoryRoot "userland\libsys\stubs.c"
$libsysObject = Join-Path $buildRoot "busybox_libsys.o"
$kernelInclude = Join-Path $RepositoryRoot "kernel"
$outputPath = Join-Path $buildRoot "busybox"
$compiler = "$CompilerPrefix" + "gcc"
$objcopy = "$CompilerPrefix" + "objcopy"
$makeCommand = Get-Command make.exe, mingw32-make.exe -CommandType Application -ErrorAction SilentlyContinue |
    Select-Object -First 1

if (-not $makeCommand) {
    throw "GNU Make is required. Add make.exe or mingw32-make.exe to PATH."
}
if (-not (Get-Command $compiler -ErrorAction SilentlyContinue)) {
    throw "Cross compiler '$compiler' was not found on PATH."
}
if (-not (Get-Command $objcopy -ErrorAction SilentlyContinue)) {
    throw "Cross objcopy '$objcopy' was not found on PATH."
}

New-Item -ItemType Directory -Force -Path $buildRoot | Out-Null

if (-not (Test-Path $archivePath)) {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    $uri = "https://www.busybox.net/downloads/$archiveName"
    Write-Host "Downloading BusyBox $version..."
    Invoke-WebRequest -Uri $uri -OutFile $archivePath
}

$actualHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $archivePath).Hash.ToLowerInvariant()
if ($actualHash -ne $archiveHash) {
    throw "BusyBox source checksum mismatch. Expected $archiveHash; got $actualHash."
}

if (-not (Test-Path (Join-Path $sourceRoot "Makefile"))) {
    if (Test-Path $sourceRoot) {
        Remove-Item -Recurse -Force $sourceRoot
    }
    & tar.exe -xjf $archivePath -C $buildRoot
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to extract BusyBox source archive."
    }
}

$startupFlags = @(
    "-m32", "-mno-mmx", "-mno-sse", "-mno-sse2",
    "-ffreestanding", "-fno-pic", "-fno-pie",
    "-fno-stack-protector", "-fno-builtin",
    "-c", $startupSource, "-o", $startupObject
)
& $compiler @startupFlags
if ($LASTEXITCODE -ne 0) {
    throw "Failed to compile the mini-os BusyBox entry point."
}

$libsysFlags = @(
    "-m32", "-mno-mmx", "-mno-sse", "-mno-sse2",
    "-ffreestanding", "-fno-pic", "-fno-pie",
    "-fno-stack-protector", "-fno-builtin", "-O2",
    "-I", $kernelInclude, "-c", $libsysSource, "-o", $libsysObject
)
& $compiler @libsysFlags
if ($LASTEXITCODE -ne 0) {
    throw "Failed to compile the mini-os Newlib syscall layer."
}

Push-Location $sourceRoot
try {
    $env:KCONFIG_ALLCONFIG = $configPath
    & $makeCommand.Source "allnoconfig"
    if ($LASTEXITCODE -ne 0) {
        throw "BusyBox allnoconfig failed."
    }

    $requiredApplets = @(
        "BUSYBOX", "BASENAME", "CAT", "CP", "DIRNAME", "ECHO", "FALSE", "GREP",
        "HEAD", "LS", "MKDIR", "MV", "PWD", "RM", "RMDIR", "TAIL",
        "TRUE", "UNAME", "WC"
    )
    $generatedConfig = Get-Content -Raw ".config"
    foreach ($applet in $requiredApplets) {
        if ($generatedConfig -notmatch "(?m)^CONFIG_$applet=y$") {
            throw "BusyBox configuration did not enable required applet: $applet"
        }
    }

    & $makeCommand.Source "-j$Jobs" "CROSS_COMPILE=$CompilerPrefix" "LDLIBS=-Wl,--start-group -lc -lm -lgcc -Wl,--end-group" "busybox"
    if ($LASTEXITCODE -ne 0) {
        throw "BusyBox cross-compilation failed."
    }

    $flatPath = Join-Path $sourceRoot "busybox.flat"
    & $objcopy "-O" "binary" (Join-Path $sourceRoot "busybox") $flatPath
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to convert BusyBox into a mini-os flat image."
    }

    $bytes = [System.IO.File]::ReadAllBytes($flatPath)
    if ($bytes.Length -lt 20 -or $bytes.Length -gt 0x100000) {
        throw "BusyBox image size $($bytes.Length) is outside the mini-os image limits."
    }

    $magic = [BitConverter]::ToUInt32($bytes, 0)
    $entry = [BitConverter]::ToUInt32($bytes, 4)
    $textEnd = [BitConverter]::ToUInt32($bytes, 8)
    $rodataEnd = [BitConverter]::ToUInt32($bytes, 12)
    $imageEnd = [BitConverter]::ToUInt32($bytes, 16)
    if ($magic -ne 0x4D4F5341 -or $entry -lt 20 -or $entry -ge $textEnd -or
        $textEnd -lt 0x1000 -or ($textEnd % 0x1000) -ne 0 -or
        $rodataEnd -lt $textEnd -or ($rodataEnd % 0x1000) -ne 0 -or
        $imageEnd -lt $rodataEnd -or ($imageEnd % 0x1000) -ne 0 -or
        $imageEnd -gt 0x100000 -or $bytes.Length -gt $imageEnd) {
        throw "BusyBox output does not contain a valid mini-os flat application header."
    }

    Copy-Item -Force $flatPath $outputPath
    Write-Host "BusyBox $version built: $outputPath ($($bytes.Length) bytes)"
    Write-Host "Enabled applets: basename cat cp dirname echo false grep head ls mkdir mv pwd rm rmdir tail true uname wc"
}
finally {
    Remove-Item Env:KCONFIG_ALLCONFIG -ErrorAction SilentlyContinue
    Pop-Location
}
