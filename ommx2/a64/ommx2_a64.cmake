# Copyright © 2026 Ruben Aparicio (@raparici)
# SPDX-License-Identifier: MPL-2.0
#
# OMMX2 on AArch64: attaches the backend to a board's a64/ build (wraps, register reservation, post-link audit).

get_filename_component(OMMX2_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(OMMX2_RESIDENTS 16 17 18 22 23 24 25 26 27 28 29 31)   # ommx2_reglock.h names the same twelve
set(OMMX2_RESERVE_FLAGS "")
foreach(r ${OMMX2_RESIDENTS})
    string(APPEND OMMX2_RESERVE_FLAGS " -ffixed-q${r} -ffixed-v${r} -ffixed-d${r}")
endforeach()
string(JOIN "," OMMX2_RESIDENT_LIST ${OMMX2_RESIDENTS})
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${OMMX2_RESERVE_FLAGS} -include ${OMMX2_DIR}/a64/ommx2_reglock.h")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${OMMX2_RESERVE_FLAGS} -include ${OMMX2_DIR}/a64/ommx2_reglock.h")
add_compile_definitions(BM25_OMMX2=1)
message("-- [ommx2] OMMX2 on the a64: residents v${OMMX2_RESIDENT_LIST} reserved, three wraps, the ELF audit")

function(ommx2_a64_attach target)
    target_sources(${target} PRIVATE
        ${OMMX2_DIR}/a64/ommx2_a64.c
        ${OMMX2_DIR}/a64/ommx2_emit.c
        ${OMMX2_DIR}/a64/ommx2_banks.c
        ${OMMX2_DIR}/a64/ommx2_oncall.c)
    target_include_directories(${target} PRIVATE ${OMMX2_DIR}/gen ${OMMX2_DIR}/a64 ${OMMX2_DIR}/../src/de10nano/agent3d)
    separate_arguments(OMMX2_CALLABLE UNIX_COMMAND "${M68K_SAVED_TEMPS} ${M68K_FIXED_REGS}")
    set_source_files_properties(${OMMX2_DIR}/a64/ommx2_oncall.c TARGET_DIRECTORY ${target}
        PROPERTIES COMPILE_OPTIONS "${OMMX2_CALLABLE}")
    # the PPC core keeps v22-v26 as its own GPR file (its own register variables): no lock header there
    file(GLOB OMMX2_PPC_UNITS ${CMAKE_SOURCE_DIR}/src/PPC_*.cpp ${CMAKE_SOURCE_DIR}/src/ppc/*.cpp ${CMAKE_SOURCE_DIR}/src/ppc/*.c)
    foreach(u ${OMMX2_PPC_UNITS})
        set_property(SOURCE ${u} TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_DEFINITIONS OMMX2_NO_REGLOCK=1)
    endforeach()
    target_link_options(${target} PRIVATE
        -Wl,--wrap=EMIT_lineF
        -Wl,--wrap=M68K_GetINSNLength
        -Wl,--wrap=EMIT_line4
        -Wl,--wrap=RA_ClearChangedMask)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND python3 ${OMMX2_DIR}/a64/tools/ommx2_reg_audit.py
                --objdump ${BM25_TOOLCHAIN_BIN}/aarch64-none-elf-objdump
                --nm ${BM25_TOOLCHAIN_BIN}/aarch64-none-elf-nm
                --residents ${OMMX2_RESIDENT_LIST}
                $<TARGET_FILE:${target}>
        COMMENT "[ommx2] the resident-register audit of $<TARGET_FILE_NAME:${target}>"
        VERBATIM)
endfunction()
