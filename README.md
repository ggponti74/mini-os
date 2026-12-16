## mini-os

Test with <https://nadchif.github.io/in-browser-virtual-machine/>

### Windows portable GCC/Newlib setup

The portable Windows i686-elf GCC bundle is built without target C library
headers. Install Newlib separately using the existing compiler and a MinGW64
environment with Bash, `cygpath`, GNU Make, and the usual build utilities on
PATH:

```powershell
tools\\build-windows.ps1 -Target newlib
tools\\build-windows.ps1 -Target busybox
```

Newlib 4.4.0.20231231 is checksum-verified and installed alongside the
portable toolchain. GCC and binutils are not rebuilt. The BusyBox target checks
for the Newlib headers and library before starting its build.

### Newlib smoke test

On a Windows MinGW64 environment, install Newlib as above, then build the
sample:

```powershell
tools\\build-windows.ps1 -Target newlib-smoke
```

On a POSIX build host, the optional i686-elf GCC/Newlib toolchain can still be
built with:

```sh
bash tools/build_i686_elf_newlib.sh
make newlib-smoke
make iso
```

The sample is added to the initrd when present and exercises Newlib `printf`,
`sbrk`, `malloc`, `calloc`, `realloc`, and the supported file syscalls. Flat
applications receive a separate heap beginning after their linked image and
BSS, bounded by the reserved application memory region. This keeps Newlib
allocations out of the kernel heap. `make newlib-smoke` builds the executable
and refreshes the initrd; `make iso` then builds the test ISO with the sample
included. Run `newlib-smoke` from the OS shell to return to the prompt after it
completes. This validates a narrow static Newlib target; it is not full POSIX
conformance or a general ELF process loader.
