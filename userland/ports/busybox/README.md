# BusyBox port for mini-os

This port starts with BusyBox 1.37.0 and a deliberately small set of applets.
The upstream source archive is downloaded on demand and checked against its
published SHA-256 digest before extraction.

## Build

On Windows, use the repository's configured i686-elf/Newlib toolchain:

```powershell
powershell -ExecutionPolicy Bypass -File tools\build-windows.ps1 -Target busybox
```

On a POSIX host with the same cross-toolchain:

```sh
CROSS_COMPILE=i686-elf- make busybox
```

The build creates `build/busybox`, a mini-os flat application image, and
refreshes `initrd.tar`. The linker script enforces the current 1 MiB
application-image limit. The source archive and extracted build tree remain
under `build/` and are not committed. The upstream BusyBox license is copied
into the initrd as `BUSYBOX-LICENSE`. Anyone distributing a built image must
also make the exact corresponding BusyBox source and the mini-os build
configuration available as required by GPL-2.0.

## Initial applets

`basename`, `cat`, `cp`, `dirname`, `echo`, `false`, `grep`,
`head`, `ls`, `mkdir`, `mv`, `pwd`, `rm`, `rmdir`, `tail`,
`true`, `uname`, and `wc`.

Applets are invoked through the multicall binary, for example:

```text
run busybox --list
run busybox echo Hello from BusyBox
run busybox ls /
run busybox cat readme.txt
```

The first port intentionally excludes the BusyBox shell, process-management
applets, networking, and applets that need terminal ioctls or unsupported
system calls. It does not create applet symlinks; mini-os currently invokes
the multicall executable with an explicit applet argument.

## Porting policy

Keep upstream sources unmodified wherever possible. Compatibility changes
belong in small, documented patches and should be justified by a failing
mini-os smoke test. Do not increase the kernel's application-size limit just
to accommodate a larger BusyBox configuration.
