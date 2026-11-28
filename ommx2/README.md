# ommx2/ — OMMX2 on AArch64

OMMX2 is the second revision of OMMX, the open vector extension of BigMig's Emu68 (see
[OMMX.md](../OMMX.md)): sixteen 128-bit registers, every operation in two widths (`.D` 64-bit,
`.Q` 128-bit), a binary32 float group, `OIDENT` version 2 and `ONCALL` unchanged.

| path | what it is |
|---|---|
| `gen/OMMX2.h` | the decoder tables, the instruction length rule and `ommx2_decode()` (generated from the ISA table) |
| `gen/ommx2.i` | vasm macros, so one guest source assembles for both boards (generated from the ISA table) |
| `a64/` | the AArch64 backend for upstream's `a64/` translator: three linker wraps (`EMIT_lineF`, `M68K_GetINSNLength`, `EMIT_line4`), the vector emitter, the per-task register banks, `ONCALL`'s C side, the guest's vector registers reserved in every unit, and a post-link audit that fails the build if any unit uses them |

The backend attaches from a board's build (`de25/cmake/de25.cmake` includes
`a64/ommx2_a64.cmake`) and changes nothing under `a64/`: an F-line word that is not an OMMX2
instruction, or a feature the host lacks, falls through to upstream's own Line-F trap.

MPL-2.0, like Emu68.
