# de25/ — the DE25-Nano board layer

BigMig on the Terasic DE25-Nano (Agilex 5: two Cortex-A55 and two Cortex-A76 cores) runs Emu68
bare metal on one A76, while MiSTer's Linux and its Main program keep the other cores and the
Minimig chipset runs in the FPGA. This directory builds upstream Emu68's own AArch64 translator,
[`a64/`](../a64/), into that firmware from outside `a64/`. `a64/` is upstream's, with a few fixes and the hooks this
layer attaches to.

Thank you, Michal: every instruction this image translates goes through your JIT. Upstream also has
its own `de25nano` work, where Emu68 owns the whole SoC; this layer is the other model, Emu68
sharing the SoC with Linux.

## Building

What the release uses: the [Arm GNU Toolchain](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads)
15.2.rel1 for `aarch64-none-elf` (on the `PATH`, or named by `-DBM25_TOOLCHAIN_BIN=<its bin/>`),
CMake 3.14 or later, `make` and `git`. The `a64/external/` submodules (capstone, libdeflate,
tiny-stl) must be checked out at the commits `a64/` pins.

```sh
cmake -S a64 -B build-de25 -DTARGET=virt -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE=$PWD/de25/cmake/aarch64-none-elf.cmake \
      -DCMAKE_PROJECT_Emu68_INCLUDE=$PWD/de25/cmake/de25.cmake \
      -DCMAKE_C_FLAGS="-DBM25_PPC=1 -DBM25_PPC3D=1"
make -C build-de25 Emu68.elf      # -> build-de25/Emu68.img.gz; the Main loads the raw image (gunzip it)
dtc -I dts -O dtb -o bigmig-de25.dtb de25/dts/bigmig-de25.dts
```

`de25.cmake` runs at the end of upstream's `project(Emu68)`: `TARGET=virt`'s board files are not
compiled and `de25/src/*.c` are, newlib compatibility headers are
added for the submodules, and OMMX2 ([`ommx2/`](../ommx2/README.md)) is attached through
`ommx2/a64/ommx2_a64.cmake`. Every board option defaults to its release value, except
the two in the command above: the release is built with them, and without them the image has no PowerPC side.

The PowerPC side is upstream Emu68's prebuilt PowerPC ROM and `powerpc.library` (`a64/src/boards/`), with a few
fixes; no PowerPC compiler is needed.

The image is big-endian data, as upstream builds it (`-mbig-endian`, `elf64-bigaarch64`).

## The files

| file | what it is |
|---|---|
| `include/bigmig_de25.h` | the shared-memory contract with the Main and the launcher module: the memory map, the status page, the launch page, the log ring (every word big-endian) |
| `src/de25_board.c` | the board's entry and start-up, the boot arguments, the Zorro III board dispatch |
| `src/de25_seam.c` | upstream's `ps_read_*` / `ps_write_*` bus over BigMig's AXI bridge into the FPGA (the *seam*) |
| `src/de25_irq.c` | the interrupt tick on this core's own GIC redistributor, the IPL poll, the doorbells to the Main |
| `src/de25_cpuram.c` | the two Zorro III fast RAM boards, in the A76's own memory |
| `src/de25_bigmighd.c`, `src/bigmighd_rom.h` | the BigMig hard disks: bigmigHD.device's Zorro III board and its doorbell |
| `src/de25_dtree.c`, `src/devicetree_rom.h` | the board that delivers Emu68's `devicetree.resource` |
| `src/de25_fpres.c`, `src/fpresident_rom.h`, `src/fpresident/` | the FPU math resident's board |
| `src/de25_jitlive.c` | the OSD's JIT settings, applied while the guest runs |
| `src/de25_zz9000.c`, `de25_zzrow.c`, `de25_zzvbl.c`, `de25_zzlatch.h`, `de25_vsphase.h`, `de25_hdmivbl.h` | the ZZ9000 RTG card: register page, memory, row copies, vertical blank, page flips |
| `src/de25_a3d.c`, `de25_a3d_cpu3.c`, `de25_a3d_prot.c` | BigMig 3Dx2: the shared 3D engine (`src/de10nano/agent3d/`) on the second A76 core |
| `src/de25_ppc.c`, `de25_ppc_poll.c`, `de25_ppcbus.c`, `de25_ppc*.h` | upstream Emu68's PowerPC side on the second A76 core: its start, its Amiga bus accesses, its interrupts and its calls into the 3D engine |
| `src/de25_vbr.c` | the 68k exception vector table in fast memory |
| `src/de25_uaesnd.c`, `src/de25_sharedb.c`, `src/de25_chipmirror.h` | the 16-bit sound card, the MiSTer Share doorbell, the chip RAM read mirror |
| `dts/bigmig-de25.dts`, `dts/bigmig-de25-noseam.dts` | the device tree the Main hands to Emu68 (with the seam, and without it for a first launch with any core loaded) |
| `cmake/`, `compat/` | the build: toolchain file, board options, newlib glue |

The card models (ZZ9000, uaesnd, MHI) and the 3D engine are the DE10-Nano firmware's own
(`src/de10nano/`), built here with their AArch64 paths.

## Licence

MPL-2.0, like Emu68. The ZZ9000 card model it builds is GPL-3.0-or-later (see the project README).
