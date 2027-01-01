# SPDX-License-Identifier: GPL-3.0-or-later
# The exports of a runtime library on Linux and Android, from the lists in game-build/src (pkp_rt, and the co-op runtimes of
# game-build/world).

# The names in a list: one per line, '#' lines are comments. pkp_rt.exports is a Mach-O list, so its names lose one underscore.
function(pkp_read_exports out file)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
    file(STRINGS "${file}" _names REGEX "^[A-Za-z_]")
    list(TRANSFORM _names STRIP)
    list(TRANSFORM _names REPLACE "^_" "")
    set(${out} ${_names} PARENT_SCOPE)
endfunction()

# The list as an ELF version script: `global:` is what the library exports, `local: *` hides the rest (the C++ runtime symbols a shared
# object would otherwise publish). --no-undefined would be wrong here: the lifted code's imports are resolved from the executable,
# exactly as on Windows.
function(pkp_elf_exports target)
    set(_global "")
    set(_keep "")
    foreach(_sym ${ARGN})
        string(APPEND _global "    ${_sym};\n")
        # An ELF version script only filters what is exported; unlike a Mach-O export list it does not pull the defining archive
        # member in. Nothing inside the runtime calls these (the lifted code does), so ask for them explicitly.
        list(APPEND _keep "-Wl,--undefined=${_sym}")
    endforeach()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${target}.map" "PKP_RT_1 {\n  global:\n${_global}  local: *;\n};\n")
    target_link_options(${target} PRIVATE "-Wl,--version-script=${CMAKE_CURRENT_BINARY_DIR}/${target}.map" ${_keep})
endfunction()
