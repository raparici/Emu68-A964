# Copyright © 2026 Ruben Aparicio (@raparici)
# SPDX-License-Identifier: MPL-2.0
#
# DE25-Nano: a stub PowerPC ROM header, so a64/ links without a PowerPC cross compiler.

include(ExternalProject)
function(ExternalProject_Add name)
    if(name STREQUAL "ppc_rom")
        message("-- [de25] ppc_rom ExternalProject replaced by a stub ppc_rom.h (no PowerPC cross compiler)")
        file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/include)
        set(bytes "")
        foreach(i RANGE 0 4095)
            if(i EQUAL 256)
                string(APPEND bytes "0x48,")
            else()
                string(APPEND bytes "0x00,")
            endif()
        endforeach()
        file(WRITE ${CMAKE_BINARY_DIR}/include/ppc_rom.h
            "/* STUB written by de25/cmake/ppc-rom-stub.cmake: 'b .' at the PPC reset vector */\n"
            "unsigned char ppc_rom_img[] = {${bytes}};\nunsigned int ppc_rom_img_len = 4096;\n")
        add_custom_target(ppc_rom)
    else()
        _ExternalProject_Add(${name} ${ARGN})
    endif()
endfunction()
