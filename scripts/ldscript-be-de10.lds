/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* Linker script for the DE10-Nano (big-endian BE8, linked at 0xff800000, the late sections that keep the hot code in place). */

FORCE_COMMON_ALLOCATION

SECTIONS
{
    . = 0xff800000;

    __bootstrap_start = . ;

    .text :
    {
        *(.startup)
        PROVIDE(g_note_build_id = .);
        *(.note.gnu.build-id)
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *a3d_r8.c.obj *zz_aprime.c.obj *zz_r9.c.obj *jit_r10c.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj *guest_mmu.c.obj *jit_gmmu_xl.c.obj) .text)
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *a3d_mgl.c.obj *mgl_stage.c.obj *a3d_r8.c.obj *zz_aprime.c.obj *zz_r9.c.obj *jit_r10c.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj *guest_mmu.c.obj *jit_gmmu_xl.c.obj) .text.*)
        *(.stub)
        *(.gnu.warning)
        *(.gnu.linkonce.t.*)

        . = ALIGN(0x20);
        *(.vectors)

        *(.a3d_textend)
        *(.a3d_textend_rodata)
        *zz_aprime.c.obj(.text .text.* .rodata .rodata.*)
        *(.r9_textend)
        *(.r9_textend_rodata)
        *(.r10_textend)
        *(.r10_textend_rodata)
        __a3d_tr_start = .;
        *(.a3d_tr_text)
        ASSERT(DEFINED(gmmu_reset) || ALIGN(__a3d_tr_start, 0x1000) == ALIGN(., 0x1000), "fw 0.9.355: .a3d_tr_text crossed .rodata's page -- .rodata would move (not checked in a -DEMU68_GUEST_MMU=ON image, whose hooks move everything anyway)");
        __zzclut_start = .;
        *(.zzclut_textend)
        ASSERT(DEFINED(g_cpuram_low_rom_base) || ALIGN(__zzclut_start, 0x1000) == ALIGN(., 0x1000), "fw 0.9.377.3: .zzclut_textend crossed .rodata's page -- .rodata would move");
        __palias_start = .;
        *(.palias_textend)
        *(.palias_textend_data)
        ASSERT(DEFINED(g_cpuram_low_rom_base) || ALIGN(__palias_start, 0x1000) == ALIGN(., 0x1000), "fw 0.9.387: .palias_textend crossed .rodata's page -- .rodata would move");
        __palias2_start = .;
        *(.palias_textend2)
        *(.palias_textend2_data)
        ASSERT(DEFINED(g_cpuram_low_rom_base) || ALIGN(__palias_start, 0x1000) == ALIGN(., 0x1000), "fw 0.9.388: .palias_textend2 crossed .rodata's page -- .rodata would move");
    }

    .rodata ALIGN(0x1000) :
    {
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *a3d_r8.c.obj *zz_aprime.c.obj *zz_r9.c.obj *jit_r10c.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj *guest_mmu.c.obj *jit_gmmu_xl.c.obj) .rodata)
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *a3d_mgl.c.obj *mgl_stage.c.obj *a3d_r8.c.obj *zz_aprime.c.obj *zz_r9.c.obj *jit_r10c.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj *guest_mmu.c.obj *jit_gmmu_xl.c.obj) .rodata.*)
        *(.gnu.linkonce.r.*)

        . = ALIGN(32);
        __boards_start = .;
        *(.boards.z2)
        *(.boards.z3)
        *(.boards.z9)
        *(.boards)
        *(.boards.zl)
        LONG(0)
        __boards_end = .;
    }
    .rodata1 : { *(.rodata1) }

    .sdata2 : { *(.sdata2) *(.sdata2.*) *(.gnu.linkonce.s2.*) }
    .sbss2  : { *(.sbss2) *(.sbss2.*) *(.gnu.linkonce.sb2.*) }

    .late_pad ALIGN(0x20) :
    {
        *(.w26_late_text)
        *(.w28_late_text)
        *(.w28_late_data)
    }
    ASSERT(DEFINED(g_cpuram_low_rom_base) || ADDR(.late_pad) + SIZEOF(.late_pad) <= ALIGN(ADDR(.late_pad), 0x1000), "fw 0.9.390.8: .late_pad crossed .data's page -- .data, .mmu and .bss would move")

    .data ALIGN(0x1000) :
    {
        *core.bin.o(.data)
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *a3d_r8.c.obj *jit_r10c.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj *guest_mmu.c.obj *jit_gmmu_xl.c.obj) .data)
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *a3d_r8.c.obj *jit_r10c.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj *guest_mmu.c.obj *jit_gmmu_xl.c.obj) .data.*)
        *(.gnu.linkonce.d.*)
    }

    .data1              : { *(.data1) }
    .eh_frame           : { KEEP (*(.eh_frame)) }
    .gcc_except_table   : { *(.gcc_except_table) }

    .a3d_late ALIGN(0x20) :
    {
        *(.a3d_late_text)
        *a3d_mgl.c.obj(.text .text.* .rodata .rodata.*)
        *mgl_stage.c.obj(.text .text.* .rodata .rodata.*)
        *(.a3d_late2_text)
        *(.gmmu_late_text) *(.gmmu_late_rodata)
        *(.w28_cold_text)
        *(.lwpost_text)
        *(.b192_late_text)
    }
    ASSERT((DEFINED(seam_lw_write) && !DEFINED(jit_fs_now)) ? ALIGN(seam_lw_write, 0x4000) == ALIGN(ADDR(.a3d_late) + SIZEOF(.a3d_late), 0x4000) : 1, "fw 0.9.392.3: .lwpost_text crossed the MMU table's 16 KB boundary -- .mmu and .bss would move")

    .sdata ALIGN(0x1000) :
    {
        *(.sdata)
        *(.sdata.*)
        *(.gnu.linkonce.s.*)
    }

    .mmu ALIGN(0x4000) :
    {
        *(.mmu)
    }

    __bss_start = . ;

    .sbss ALIGN(0x1000) :
    {
        *(.sbss)
        *(.sbss.*)
        *(.gnu.linkonce.sb.*)
        *(.scommon)
    }

    .bss ALIGN(0x1000) :
    {
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *jit_r10c.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj) .bss)
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *jit_r10c.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj) .bss.[!~]*)
        *(.gnu.linkonce.b.*)
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj) COMMON)
        *(.bss.~a3d_r8)
        *(.bss.~zz_ap)
        *(.bss.~r9)
        *(EXCLUDE_FILE(*a3d_mglc.c.obj *mgl_geom.c.obj *mgl_state.c.obj *mgl_math.c.obj *mgl_rsplan.c.obj *mgl_abi5.c.obj *mgl_glu.c.obj *mgl_light.c.obj *mgl_glutq.c.obj *mgl_mtex.c.obj *mgl_readpx.c.obj *mgl_texds.c.obj *mgl_texgen.c.obj *jit_r10a1.c.obj *jit_b162.c.obj *jit_b166.c.obj *a3d_heapb.c.obj) .bss.~[!b]*)
        *jit_r10c.c.obj(.bss .bss.* COMMON)
        *jit_r10a1.c.obj(.bss .bss.* COMMON)
        *a3d_heapb.c.obj(.bss .bss.* COMMON)
        *(.bss.~b*)
    }
    .xmas_gap ALIGN(0x20) :
    {
        *(.xmas_tail_text) *(.xmas_tail_text.1)
    }
    ASSERT(SIZEOF(.xmas_gap) == 0 || ALIGN(ADDR(.xmas_gap) + SIZEOF(.xmas_gap), 0x1000) == ALIGN(ADDR(.bss) + SIZEOF(.bss), 0x1000), "fw 0.9.392.5: .xmas_gap crossed .bss's last page -- .a3d_tail and the heap would move")
    . = ALIGN(0x1000);

    __bss_end = SIZEOF(.xmas_gap) ? ADDR(.xmas_gap) : . ;

    .a3d_tail ALIGN(0x20) :
    {
        *(.a3d_tail_text)
        *(.a3d_tail_rodata)
        *a3d_r8.c.obj(.text .text.* .rodata .rodata.* .data .data.*)
        *(.b157_tail_text)
        *(.fpfix_tail_text)
        *(.r9_tail_text)
        *(.r9_tail_rodata)
        *zz_r9.c.obj(.text .text.* .rodata .rodata.*)
        *(.hunt_tail_text)
        *(.r10_tail_text)
        *(.r10_tail_rodata)
        *(.fix_tail_text)
        *(.zznet_tail_text)
        *(.r10c_tail_text)
        *(.r10c_tail_rodata)
        *jit_r10c.c.obj(.text .text.* .rodata .rodata.* .data .data.*)
        *(.r10c2_tail_rodata)       /* M68k_Translator.c's translator and five of its statics, for jit_r10c.c */
        *(.bw_tail_text)
        *(.r10e_tail_text)
        *(.r10a1_tail_text)
        *(.r10a1_tail_rodata)
        *jit_r10a1.c.obj(.text .text.* .rodata .rodata.* .data .data.*)
        *a3d_heapb.c.obj(.text .text.* .rodata .rodata.* .data .data.*)
        __mglc_start = .;
        *(.mglc_tail_text)
        *a3d_mglc.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_geom.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_state.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_math.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_rsplan.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_abi5.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_glu.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_light.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_glutq.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_mtex.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_readpx.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_texds.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *mgl_texgen.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        __mglc_end = .;
        __hostq_start = .;
        *(.hostq_tail_text)
        *(.hostq_tail_data)
        __hostq_end = .;
        __b117_start = .;
        *(.b117_tail_text)
        *(.b117_tail_rodata)
        *(.ptc_tail_text)
        *(.ptc_tail_data)
        *(.b182_tail_text)
        *(.zzleg_tail_text)
        *(.xmas_tail_data)
        __b117_end = .;
        . = __mglc_start + 0x4947C;
        *(.b162_tail_text)
        *(.b162_tail_data)
        *jit_b162.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *(.b166_tail_text)
        *(.b166_tail_data)
        *jit_b166.c.obj(.text .text.* .rodata .rodata.* .data .data.* .bss .bss.* COMMON)
        *(.l2c1_tail_text)
        *(.l2c1_tail_rodata)
        *(.l2c1_tail_data)
        *(.zzline_tail_text)
        *guest_mmu.c.obj(.text .text.* .rodata .rodata.* .data .data.*)
        *jit_gmmu_xl.c.obj(.text .text.* .rodata .rodata.* .data .data.*)
        *(.w31_tail_text)
    }
    ASSERT(__mglc_end <= __mglc_start + 0x4947C, "the GL core outgrew its slot (fw 0.9.352): raise it by 0x2000")
    ASSERT(__hostq_end <= __mglc_start + 0x4947C, "the GL core + hostq.c outgrew the GL core's slot (fw 0.9.369): raise it by 0x2000")
    ASSERT(__b117_end <= __mglc_start + 0x4947C, "the GL core + hostq.c + the 3D engine's late functions outgrew the GL core's slot (fw 0.9.371): raise it by 0x2000")
    . = ALIGN(0x1000);

    _end = . ;

    __bootstrap_end = . ;

    .trailer ALIGN(4) :
    {
    LONG(0)
    LONG(0)
    LONG(0x01000000)
    LONG(0x04000000)
    LONG(0x44544f4b)    /* DTOK */
    LONG(0x20000000)
    LONG(0x04000000)
    LONG(0x5250544c)
    }
}
