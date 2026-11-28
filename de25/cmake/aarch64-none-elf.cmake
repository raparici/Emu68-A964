# Copyright © 2026 Ruben Aparicio (@raparici)
# SPDX-License-Identifier: MPL-2.0
#
# DE25-Nano: the toolchain file (Arm GNU Toolchain aarch64-none-elf, big-endian image).

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
if(NOT BM25_TOOLCHAIN_BIN)
    if(DEFINED ENV{BM25_TOOLCHAIN_BIN})
        set(BM25_TOOLCHAIN_BIN $ENV{BM25_TOOLCHAIN_BIN})
    else()
        find_program(BM25_TOOLCHAIN_GCC aarch64-none-elf-gcc)
        if(NOT BM25_TOOLCHAIN_GCC)
            message(FATAL_ERROR "aarch64-none-elf-gcc is not on the PATH: add the Arm GNU Toolchain 15.2.rel1 "
                                "(aarch64-none-elf) bin/ directory to it, or pass -DBM25_TOOLCHAIN_BIN=<that directory>")
        endif()
        get_filename_component(BM25_TOOLCHAIN_BIN ${BM25_TOOLCHAIN_GCC} DIRECTORY)
    endif()
endif()
set(BM25_TOOLCHAIN_BIN ${BM25_TOOLCHAIN_BIN} CACHE PATH "aarch64-none-elf bin directory")
# the compiler checks' own projects (try_compile) get the same directory, not a guess of their own
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES BM25_TOOLCHAIN_BIN)
set(CMAKE_C_COMPILER ${BM25_TOOLCHAIN_BIN}/aarch64-none-elf-gcc)
set(CMAKE_CXX_COMPILER ${BM25_TOOLCHAIN_BIN}/aarch64-none-elf-g++)
set(CMAKE_AR ${BM25_TOOLCHAIN_BIN}/aarch64-none-elf-ar)
set(CMAKE_RANLIB ${BM25_TOOLCHAIN_BIN}/aarch64-none-elf-ranlib)
set(CMAKE_OBJCOPY ${BM25_TOOLCHAIN_BIN}/aarch64-none-elf-objcopy)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
