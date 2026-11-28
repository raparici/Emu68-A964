# Copyright © 2026 Ruben Aparicio (@raparici)
# SPDX-License-Identifier: MPL-2.0
#
# DE25-Nano: newlib glue for a64/'s capstone and tiny-stl submodules.

add_compile_options("SHELL:-include ${CMAKE_CURRENT_LIST_DIR}/../compat/submodule-compat.h")
