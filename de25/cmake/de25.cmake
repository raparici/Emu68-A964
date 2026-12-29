# Copyright © 2026 Ruben Aparicio (@raparici)
# SPDX-License-Identifier: MPL-2.0
#
# DE25-Nano: the board layer, added to the a64/ CMake project from outside it.

get_filename_component(BM25_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

include(${CMAKE_CURRENT_LIST_DIR}/ppc-rom-stub.cmake)

# newlib compat: math.h shim first on the system include path, for everything
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -isystem ${BM25_DIR}/compat")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -isystem ${BM25_DIR}/compat")
if(CMAKE_C_FLAGS MATCHES "-DBM25_PPCDIAG=1")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DBM25_PPCDIAG=1")
endif()
if(CMAKE_C_FLAGS MATCHES "-DBM25_PPC_QUIET=([01])")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DBM25_PPC_QUIET=${CMAKE_MATCH_1}")
endif()
# ...and the force-include for the two submodule projects only (scoped by their project() call)
set(CMAKE_PROJECT_capstone_INCLUDE ${CMAKE_CURRENT_LIST_DIR}/submodule-newlib.cmake)
set(CMAKE_PROJECT_tinystl_INCLUDE ${CMAKE_CURRENT_LIST_DIR}/submodule-newlib.cmake)

add_compile_definitions(PISTORM PISTORM_ANY_MODEL BIGMIG_DE25)
set(ENABLE_DISASM OFF CACHE BOOL "Enable disassembler" FORCE)
add_compile_definitions(EMU68_LRU_SET_COUNT=1024)
# The PowerPC's timer, stop and restart come from ppc_platform_poll() at each PPCMainLoop dispatch, which chained
# PPC units (upstream v26.0) would skip while INT64 is 0. Off until the poll is reached another way.
add_compile_definitions(EMU68_PPC_CHAINING=0)
# Emu68's own memory at the top of the node as before v26.0 (32 MB of kernel pages): with 48 it would reach into
# the ZZ9000 VRAM below it (bigmig_de25.h), and the board would turn the card off.
add_compile_definitions(KERNEL_SYS_PAGES=16)
set(BM25_CHIPMIRROR_DEFAULT 1 CACHE STRING "1 = the chip-RAM read mirror on at boot (the board's default); 0 = the twin")
add_compile_definitions(BM25_CHIPMIRROR_DEFAULT=${BM25_CHIPMIRROR_DEFAULT})
include_directories(${CMAKE_SOURCE_DIR}/src/pistorm ${BM25_DIR}/include)

include(${BM25_DIR}/../ommx2/a64/ommx2_a64.cmake)

function(bigmig_de25_finish)
    if(NOT "${TARGET}" STREQUAL "virt")
        message(FATAL_ERROR "de25.cmake builds on TARGET=virt (got '${TARGET}')")
    endif()
    if(NOT "${VARIANT}" STREQUAL "none")
        message(FATAL_ERROR "de25.cmake brings its own bus; VARIANT must stay 'none' (got '${VARIANT}')")
    endif()
    set_source_files_properties(
        ${CMAKE_SOURCE_DIR}/src/virt/start_virt.c
        ${CMAKE_SOURCE_DIR}/src/virt/support_virt.c
        TARGET_DIRECTORY Emu68.elf
        PROPERTIES HEADER_FILE_ONLY ON)
    target_sources(Emu68.elf PRIVATE
        ${BM25_DIR}/src/de25_board.c
        ${BM25_DIR}/src/de25_capstone_compat.c
        ${BM25_DIR}/src/de25_seam.c
        ${BM25_DIR}/src/de25_irq.c
        ${BM25_DIR}/src/de25_c68prof.c
        ${BM25_DIR}/src/de25_cpuram.c
        ${BM25_DIR}/src/de25_uaesnd.c     # its .boards.z2 slot after the fast RAM cards'
        ${BM25_DIR}/src/de25_bigmighd.c
        ${BM25_DIR}/src/de25_dtree.c
        ${BM25_DIR}/src/de25_fpres.c
        ${BM25_DIR}/src/de25_vbr.c
        ${BM25_DIR}/src/de25_jitlive.c
        ${BM25_DIR}/src/de25_zz9000.c)    # last: its .boards.z3 slot follows every other board's
    set(BM25_UAS ${BM25_DIR}/../src/de10nano/uaesnd)
    set(BM25_MHI ${BM25_DIR}/../src/de10nano/mhi)
    target_sources(Emu68.elf PRIVATE ${BM25_UAS}/uaesnd_card.c ${BM25_UAS}/uaesnd_mix.c ${BM25_UAS}/uaesnd_ring.c
        ${BM25_MHI}/mhi_fw.c)
    set_source_files_properties(${BM25_UAS}/uaesnd_card.c ${BM25_UAS}/uaesnd_mix.c ${BM25_UAS}/uaesnd_ring.c
        ${BM25_MHI}/mhi_fw.c
        TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-U__ARM_NEON__;-U__ARM_NEON;-mgeneral-regs-only;-DEMU68_UAESND;-DUAESND_REASSERT_TICKS=6u")
    set(BM25_ZZ ${BM25_DIR}/../src/de10nano/zz9000)
    target_sources(Emu68.elf PRIVATE ${BM25_ZZ}/zz_card.c ${BM25_ZZ}/zz_queue.c ${BM25_ZZ}/gfx.c ${BM25_ZZ}/zz_aprime.c)
    set_source_files_properties(${BM25_ZZ}/zz_card.c ${BM25_ZZ}/zz_queue.c ${BM25_ZZ}/gfx.c ${BM25_ZZ}/zz_aprime.c
        TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-U__ARM_NEON__;-U__ARM_NEON;-mgeneral-regs-only;-DGFX_NO_FLOAT;-Wno-implicit-fallthrough;-Wno-int-to-pointer-cast;-Wno-type-limits;-Wno-unused-parameter;-Wno-misleading-indentation;-DEMU68_A3D")
    set_property(SOURCE ${BM25_DIR}/src/de25_zz9000.c TARGET_DIRECTORY Emu68.elf APPEND PROPERTY COMPILE_OPTIONS -DEMU68_A3D)
    target_sources(Emu68.elf PRIVATE ${BM25_DIR}/src/de25_a3d_prot.c)
    set_source_files_properties(${BM25_DIR}/src/de25_a3d_prot.c TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-mgeneral-regs-only")
    target_sources(Emu68.elf PRIVATE ${BM25_DIR}/src/de25_zzvbl.c)
    set_source_files_properties(${BM25_DIR}/src/de25_zzvbl.c TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-mgeneral-regs-only;-fno-tree-loop-distribute-patterns")
    target_sources(Emu68.elf PRIVATE ${BM25_DIR}/src/de25_sharedb.c)
    set_source_files_properties(${BM25_DIR}/src/de25_sharedb.c TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-mgeneral-regs-only;-fno-tree-loop-distribute-patterns")
    target_sources(Emu68.elf PRIVATE ${BM25_DIR}/src/de25_zzrow.c)
    set_source_files_properties(${BM25_DIR}/src/de25_zzrow.c TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-mgeneral-regs-only;-fno-tree-loop-distribute-patterns")
    set_property(SOURCE ${BM25_ZZ}/zz_card.c ${BM25_ZZ}/zz_queue.c ${BM25_ZZ}/gfx.c TARGET_DIRECTORY Emu68.elf
        APPEND PROPERTY COMPILE_OPTIONS -DBM25_ZZROW_FAST=1)
    target_sources(Emu68.elf PRIVATE ${BM25_DIR}/src/de25_a3d_cpu3.c)
    set_source_files_properties(${BM25_DIR}/src/de25_a3d_cpu3.c TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-mgeneral-regs-only")
    target_sources(Emu68.elf PRIVATE ${BM25_DIR}/src/de25_ppc.c ${BM25_DIR}/src/de25_ppc_poll.c
        ${BM25_DIR}/src/de25_ppcbus.c)
    target_sources(Emu68.elf PRIVATE ${BM25_DIR}/src/de25_ppcdiag.c)
    set_source_files_properties(${BM25_DIR}/src/de25_ppcdiag.c TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-mgeneral-regs-only;-fno-tree-loop-distribute-patterns")
    set_source_files_properties(${BM25_DIR}/src/de25_ppc_poll.c ${BM25_DIR}/src/de25_ppcbus.c TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-mgeneral-regs-only;-fno-tree-loop-distribute-patterns;-ffixed-x12;-ffixed-x13;-ffixed-x14;-ffixed-x15;-ffixed-x16;-ffixed-x17;-ffixed-x18;-ffixed-x19;-ffixed-x20;-ffixed-x21;-ffixed-x22;-ffixed-x23;-ffixed-x24;-ffixed-x25;-ffixed-x26;-ffixed-x27;-ffixed-x28;-ffixed-x29")
    set(BM25_A3D ${BM25_DIR}/../src/de10nano/agent3d)
    set(BM25_A3D_CORE ${BM25_A3D}/a3d_agent.c ${BM25_A3D}/a3d_draw.c ${BM25_A3D}/a3d_tex.c ${BM25_A3D}/a3d_bin.c
        ${BM25_A3D}/a3d_guest.c ${BM25_A3D}/a3d_heap.c ${BM25_A3D}/a3d_listdec.c ${BM25_A3D}/a3d_be_null.c
        ${BM25_A3D}/a3d_be_soft.c ${BM25_A3D}/a3d_be_fabric.c ${BM25_A3D}/a3d_r8.c)
    set(BM25_A3D_MGL ${BM25_A3D}/a3d_mgl.c ${BM25_A3D}/mgl/mgl_stage.c)
    set(BM25_A3D_GL ${BM25_A3D}/a3d_mglc.c ${BM25_A3D}/mgl/mgl_geom.c ${BM25_A3D}/mgl/mgl_state.c
        ${BM25_A3D}/mgl/mgl_math.c ${BM25_A3D}/mgl/mgl_rsplan.c ${BM25_A3D}/mgl/mgl_abi5.c ${BM25_A3D}/mgl/mgl_glu.c
        ${BM25_A3D}/mgl/mgl_light.c ${BM25_A3D}/mgl/mgl_glutq.c ${BM25_A3D}/mgl/mgl_mtex.c ${BM25_A3D}/mgl/mgl_readpx.c
        ${BM25_A3D}/mgl/mgl_texds.c ${BM25_A3D}/mgl/mgl_texgen.c)
    set(BM25_A3D_CTXLOCK "-include${BM25_DIR}/../a64/include/RegLock.h;-ffixed-q19;-ffixed-v19;-ffixed-d19;-ffixed-q20;-ffixed-v20;-ffixed-d20;-ffixed-q21;-ffixed-v21;-ffixed-d21")
    target_sources(Emu68.elf PRIVATE ${BM25_DIR}/src/de25_a3d.c ${BM25_A3D_CORE} ${BM25_A3D_MGL} ${BM25_A3D_GL})
    target_include_directories(Emu68.elf PRIVATE ${BM25_A3D} ${BM25_A3D}/mgl)
    set_source_files_properties(${BM25_A3D_CORE} ${BM25_A3D_MGL} ${BM25_DIR}/src/de25_a3d.c
        TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-DRIX_STORE_SWAP=0;-DA3D_NO_NEON_PACK;-DA3D_PLAT_CACHED_VIEW;${BM25_A3D_CTXLOCK}")
    set_source_files_properties(${BM25_A3D_GL}
        TARGET_DIRECTORY Emu68.elf
        PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-DRIX_STORE_SWAP=0;-fno-math-errno;-Wno-error=maybe-uninitialized;-include${BM25_A3D}/a3d_mglc_fw.h;${BM25_A3D_CTXLOCK}")
    target_link_options(Emu68.elf PRIVATE -Wl,--wrap=dt_parse -Wl,--wrap=intc_global_init
        -Wl,--wrap=disasm_print_arm_only)
    if(NOT ENABLE_DISASM)
        set_property(SOURCE ${CMAKE_SOURCE_DIR}/src/aarch64/vectors.c TARGET_DIRECTORY Emu68.elf
            APPEND PROPERTY COMPILE_OPTIONS -DEMU68_ENABLE_DISASM=1)
    endif()
    set_property(SOURCE ${CMAKE_SOURCE_DIR}/src/M68k_LINE4.c TARGET_DIRECTORY Emu68.elf
        APPEND PROPERTY COMPILE_OPTIONS -include ${BM25_DIR}/include/bm25_display_compat.h)
    # OMMX2's a64 backend: its two units, the wraps, the stub engine's JIT-callable flags, the ELF audit
    ommx2_a64_attach(Emu68.elf)
    message("-- [de25] BigMig DE25 board layer: virt's board files out, de25/src in, bus = the seam")
endfunction()
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL bigmig_de25_finish)
