# Compiles XenonRecomp's output (../ppc, generated from the user's own XEX and
# never committed) into a static library. Regenerate ppc/ with:
#   tools/XenonRecomp/build/XenonRecomp/XenonRecomp config/nfsmw.toml tools/XenonRecomp/XenonUtils/ppc_context.h
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
# Built from the top-level CMakeLists.txt.
file(GLOB PPC_SOURCES ${ROOT}/ppc/*.cpp)
if(NOT PPC_SOURCES)
    message(FATAL_ERROR "No generated sources in ppc/. Run XenonRecomp first.")
endif()

# XenonRecomp's functions work on the guest's registers in memory (PPCContext).
# The build compiles a rewritten copy of them, in the build folder, that keeps
# them in variables (scripts/local_registers.py; ppc/ stays as it is): the game
# gets the same results, and its own threads need about 29% fewer of the
# processor's cycles for a frame (a race's start line on a Steam Machine).
# Without Python 3, or with OFF, ppc/ itself is compiled, as before v0.2.11.
option(SB_LOCAL_REGISTERS "Keep the guest's registers in variables inside each recompiled function (needs Python 3.9)" ON)
set(SB_LOCAL_REGISTERS_OPTIONS "" CACHE STRING "More options for scripts/local_registers.py (--poison: a test build)")
set(SB_LOCAL_REGISTERS_ON OFF)
if(SB_LOCAL_REGISTERS)
    find_package(Python3 3.9 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        set(SB_LOCAL_REGISTERS_ON ON)
        message(STATUS "Recompiled code: the guest's registers in variables (scripts/local_registers.py)")
    else()
        message(WARNING "No Python 3.9 or newer: the recompiled code is built as XenonRecomp wrote it. "
            "The game is the same, but its own code needs about 40% more processor time.")
    endif()
endif()
if(SB_LOCAL_REGISTERS_ON)
    # The functions the runtime replaces and the registers of a caller it
    # reads: from its sources, at every build (the file only changes when they
    # do).
    set(SB_REPLACED_FUNCTIONS ${CMAKE_CURRENT_BINARY_DIR}/replaced_functions.txt)
    add_custom_target(sb_replaced_functions
        COMMAND ${Python3_EXECUTABLE} -I ${ROOT}/scripts/local_registers.py replaced ${SB_REPLACED_FUNCTIONS} ${ROOT}/runtime
        BYPRODUCTS ${SB_REPLACED_FUNCTIONS}
        COMMENT "The game's functions that the runtime replaces"
        VERBATIM)
endif()

# In the list of sources of a folder of recompiled code, its ppc_recomp.*.cpp
# replaced by their rewritten copies. Another region's folder comes with the
# region's files that translate the USA's names and addresses:
#   sb_local_registers(<list variable> <folder> [<names.h> <addresses.inc>])
function(sb_local_registers list folder)
    if(NOT SB_LOCAL_REGISTERS_ON)
        return()
    endif()
    get_filename_component(name ${folder} NAME)
    set(output ${CMAKE_CURRENT_BINARY_DIR}/${name})
    set(sources)
    set(originals)
    set(copies)
    foreach(file ${${list}})
        get_filename_component(file_name ${file} NAME)
        if(file_name MATCHES "^ppc_recomp\\.[0-9]+\\.cpp$")
            list(APPEND originals ${file})
            list(APPEND copies ${output}/${file_name})
        else()
            list(APPEND sources ${file})
        endif()
    endforeach()
    set(region)
    if(ARGC GREATER 2)
        set(region --names ${ARGV2} --addresses ${ARGV3})
    endif()
    add_custom_command(OUTPUT ${copies}
        COMMAND ${Python3_EXECUTABLE} -I ${ROOT}/scripts/local_registers.py rewrite ${folder} ${output}
            --replaced ${SB_REPLACED_FUNCTIONS} ${region} ${SB_LOCAL_REGISTERS_OPTIONS}
        DEPENDS ${ROOT}/scripts/local_registers.py ${SB_REPLACED_FUNCTIONS} ${originals} ${ARGV2} ${ARGV3}
        COMMENT "Keeping the guest's registers in variables: ${name}"
        VERBATIM)
    set(${list} ${sources} ${copies} PARENT_SCOPE)
endfunction()

sb_local_registers(PPC_SOURCES ${ROOT}/ppc)
add_library(NfsmwRecompLib STATIC ${PPC_SOURCES})
target_compile_features(NfsmwRecompLib PUBLIC cxx_std_20)
target_include_directories(NfsmwRecompLib PUBLIC
    ${ROOT}/ppc
    ${ROOT}/tools/XenonRecomp/XenonUtils
    ${ROOT}/tools/XenonRecomp/thirdparty/simde)
target_compile_options(NfsmwRecompLib PRIVATE
    -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable
    -fno-strict-aliasing)
# The PowerPC's additions wrap around; C++'s signed ones may not.
if(SB_MSVC_FRONTEND)
    target_compile_options(NfsmwRecompLib PRIVATE /clang:-fwrapv)
else()
    target_compile_options(NfsmwRecompLib PRIVATE -fwrapv)
endif()
if(SB_LOCAL_REGISTERS_ON)
    # <cpu/local_registers.h>, after the folders of the recompiled code
    target_include_directories(NfsmwRecompLib PRIVATE ${ROOT}/runtime)
    add_dependencies(NfsmwRecompLib sb_replaced_functions)
endif()
if(SB_MSVC_FRONTEND)
    # clang-cl has no -include: /FI, in the same order. The third, on
    # Windows only, aligns the guest's jmp_bufs for the CRT's setjmp
    # (runtime/platform/win32/guest_setjmp.h).
    target_compile_options(NfsmwRecompLib PRIVATE
        "/FI${ROOT}/runtime/cpu/indirect.h"
        "/FI${ROOT}/runtime/cpu/guest_time.h"
        "/FI${ROOT}/runtime/platform/win32/guest_setjmp.h")
else()
    target_compile_options(NfsmwRecompLib PRIVATE
        # Checked indirect calls (runtime/cpu/indirect.cpp). SHELL: keeps each
        # -include with its file (CMake drops a repeated plain -include).
        "SHELL:-include \"${ROOT}/runtime/cpu/indirect.h\""
        # mftb reads the game's clock, which stands still while it's suspended.
        "SHELL:-include \"${ROOT}/runtime/cpu/guest_time.h\"")
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    if(SB_MSVC_FRONTEND)
        target_compile_options(NfsmwRecompLib PRIVATE /clang:-march=x86-64-v3)
    else()
        target_compile_options(NfsmwRecompLib PRIVATE -march=x86-64-v3)
    endif()
endif()
if(IOS)
    target_compile_options(NfsmwRecompLib PRIVATE -mcpu=apple-a15)
endif()

# The European (PAL, Spanish) release's code (../ppc-pal-es: XenonRecomp with
# config/pal-es/nfsmw.toml on that disc's default.xex, then
# scripts/region_ppc.py ppc-pal-es pal_es), linked beside the USA's under
# namespace pal_es; the runtime picks one at startup (runtime/region/region.h).
# SB_PAL_ES: AUTO (when ppc-pal-es/ is there), ON (required) or OFF.
set(SB_PAL_ES AUTO CACHE STRING "Link the PAL (Spanish) release's recompiled code: AUTO, ON or OFF")
file(GLOB PPC_PAL_ES_SOURCES ${ROOT}/ppc-pal-es/*.cpp)
if(SB_PAL_ES STREQUAL "ON" AND NOT PPC_PAL_ES_SOURCES)
    message(FATAL_ERROR "SB_PAL_ES=ON, but ppc-pal-es/ has no generated sources")
endif()
if(PPC_PAL_ES_SOURCES AND NOT SB_PAL_ES STREQUAL "OFF")
    file(READ ${ROOT}/ppc-pal-es/ppc_recomp_shared.h _sb_pal_head LIMIT 64)
    if(NOT _sb_pal_head MATCHES "^// Namespaced by scripts/region_ppc.py: pal_es")
        message(FATAL_ERROR "ppc-pal-es/ isn't namespaced: run python3 scripts/region_ppc.py ppc-pal-es pal_es")
    endif()
    sb_local_registers(PPC_PAL_ES_SOURCES ${ROOT}/ppc-pal-es ${ROOT}/runtime/region/pal_es_names.h ${ROOT}/runtime/region/pal_es_addresses.inc)
    add_library(NfsmwRecompPalEsLib STATIC ${PPC_PAL_ES_SOURCES})
    target_compile_features(NfsmwRecompPalEsLib PUBLIC cxx_std_20)
    target_include_directories(NfsmwRecompPalEsLib PRIVATE
        ${ROOT}/ppc-pal-es
        ${ROOT}/tools/XenonRecomp/XenonUtils
        ${ROOT}/tools/XenonRecomp/thirdparty/simde)
    if(SB_LOCAL_REGISTERS_ON)
        target_include_directories(NfsmwRecompPalEsLib PRIVATE ${ROOT}/runtime)
        add_dependencies(NfsmwRecompPalEsLib sb_replaced_functions)
    endif()
    get_target_property(_sb_ppc_options NfsmwRecompLib COMPILE_OPTIONS)
    target_compile_options(NfsmwRecompPalEsLib PRIVATE ${_sb_ppc_options})
    set(SB_HAVE_PAL_ES ON CACHE INTERNAL "ppc-pal-es is linked")
    message(STATUS "PAL (Spanish) release: linked (ppc-pal-es/)")
else()
    set(SB_HAVE_PAL_ES OFF CACHE INTERNAL "ppc-pal-es is linked")
    message(STATUS "PAL (Spanish) release: not linked (no ppc-pal-es/, or SB_PAL_ES=OFF)")
endif()

# The European (PAL, German) release's code, the same way (../ppc-pal-de:
# XenonRecomp with config/pal-de/nfsmw.toml on that disc's default.xex, then
# scripts/region_ppc.py ppc-pal-de pal_de). Its address table and names
# (runtime/region/pal_de_addresses.inc, pal_de_names.h; docs/REGION_PAL_DE.md)
# must be there too.
# SB_PAL_DE: AUTO (when ppc-pal-de/ is there), ON (required) or OFF.
set(SB_PAL_DE AUTO CACHE STRING "Link the PAL (German) release's recompiled code: AUTO, ON or OFF")
file(GLOB PPC_PAL_DE_SOURCES ${ROOT}/ppc-pal-de/*.cpp)
if(SB_PAL_DE STREQUAL "ON" AND NOT PPC_PAL_DE_SOURCES)
    message(FATAL_ERROR "SB_PAL_DE=ON, but ppc-pal-de/ has no generated sources")
endif()
if(PPC_PAL_DE_SOURCES AND NOT SB_PAL_DE STREQUAL "OFF")
    file(READ ${ROOT}/ppc-pal-de/ppc_recomp_shared.h _sb_pal_de_head LIMIT 64)
    if(NOT _sb_pal_de_head MATCHES "^// Namespaced by scripts/region_ppc.py: pal_de")
        message(FATAL_ERROR "ppc-pal-de/ isn't namespaced: run python3 scripts/region_ppc.py ppc-pal-de pal_de")
    endif()
    foreach(_sb_generated pal_de_addresses.inc pal_de_names.h)
        if(NOT EXISTS ${ROOT}/runtime/region/${_sb_generated})
            message(FATAL_ERROR "ppc-pal-de/ is there, but runtime/region/${_sb_generated} isn't: run "
                "python3 -I survey/region_map.py table --region pal-de <usa dir> <de dir> <funcmap.tsv> (docs/REGION_PAL_DE.md)")
        endif()
    endforeach()
    sb_local_registers(PPC_PAL_DE_SOURCES ${ROOT}/ppc-pal-de ${ROOT}/runtime/region/pal_de_names.h ${ROOT}/runtime/region/pal_de_addresses.inc)
    add_library(NfsmwRecompPalDeLib STATIC ${PPC_PAL_DE_SOURCES})
    target_compile_features(NfsmwRecompPalDeLib PUBLIC cxx_std_20)
    target_include_directories(NfsmwRecompPalDeLib PRIVATE
        ${ROOT}/ppc-pal-de
        ${ROOT}/tools/XenonRecomp/XenonUtils
        ${ROOT}/tools/XenonRecomp/thirdparty/simde)
    if(SB_LOCAL_REGISTERS_ON)
        target_include_directories(NfsmwRecompPalDeLib PRIVATE ${ROOT}/runtime)
        add_dependencies(NfsmwRecompPalDeLib sb_replaced_functions)
    endif()
    get_target_property(_sb_ppc_options NfsmwRecompLib COMPILE_OPTIONS)
    target_compile_options(NfsmwRecompPalDeLib PRIVATE ${_sb_ppc_options})
    set(SB_HAVE_PAL_DE ON CACHE INTERNAL "ppc-pal-de is linked")
    message(STATUS "PAL (German) release: linked (ppc-pal-de/)")
else()
    set(SB_HAVE_PAL_DE OFF CACHE INTERNAL "ppc-pal-de is linked")
    message(STATUS "PAL (German) release: not linked (no ppc-pal-de/, or SB_PAL_DE=OFF)")
endif()

# The European (PAL, English: the UK disc) release's code, the same way
# (../ppc-pal-uk: XenonRecomp with config/pal-uk/nfsmw.toml on that disc's
# default.xex, then scripts/region_ppc.py ppc-pal-uk pal_uk; its tables come
# from the Spanish ones, docs/REGION_PAL_UK.md).
# SB_PAL_UK: AUTO (when ppc-pal-uk/ is there), ON (required) or OFF.
set(SB_PAL_UK AUTO CACHE STRING "Link the PAL (English, UK) release's recompiled code: AUTO, ON or OFF")
file(GLOB PPC_PAL_UK_SOURCES ${ROOT}/ppc-pal-uk/*.cpp)
if(SB_PAL_UK STREQUAL "ON" AND NOT PPC_PAL_UK_SOURCES)
    message(FATAL_ERROR "SB_PAL_UK=ON, but ppc-pal-uk/ has no generated sources")
endif()
if(PPC_PAL_UK_SOURCES AND NOT SB_PAL_UK STREQUAL "OFF")
    file(READ ${ROOT}/ppc-pal-uk/ppc_recomp_shared.h _sb_pal_uk_head LIMIT 64)
    if(NOT _sb_pal_uk_head MATCHES "^// Namespaced by scripts/region_ppc.py: pal_uk")
        message(FATAL_ERROR "ppc-pal-uk/ isn't namespaced: run python3 scripts/region_ppc.py ppc-pal-uk pal_uk")
    endif()
    foreach(_sb_generated pal_uk_addresses.inc pal_uk_names.h)
        if(NOT EXISTS ${ROOT}/runtime/region/${_sb_generated})
            message(FATAL_ERROR "ppc-pal-uk/ is there, but runtime/region/${_sb_generated} isn't: run "
                "python3 -I survey/sibling_map.py write <uk dir> --region pal-uk (docs/REGION_PAL_UK.md)")
        endif()
    endforeach()
    sb_local_registers(PPC_PAL_UK_SOURCES ${ROOT}/ppc-pal-uk ${ROOT}/runtime/region/pal_uk_names.h ${ROOT}/runtime/region/pal_uk_addresses.inc)
    add_library(NfsmwRecompPalUkLib STATIC ${PPC_PAL_UK_SOURCES})
    target_compile_features(NfsmwRecompPalUkLib PUBLIC cxx_std_20)
    target_include_directories(NfsmwRecompPalUkLib PRIVATE
        ${ROOT}/ppc-pal-uk
        ${ROOT}/tools/XenonRecomp/XenonUtils
        ${ROOT}/tools/XenonRecomp/thirdparty/simde)
    if(SB_LOCAL_REGISTERS_ON)
        target_include_directories(NfsmwRecompPalUkLib PRIVATE ${ROOT}/runtime)
        add_dependencies(NfsmwRecompPalUkLib sb_replaced_functions)
    endif()
    get_target_property(_sb_ppc_options NfsmwRecompLib COMPILE_OPTIONS)
    target_compile_options(NfsmwRecompPalUkLib PRIVATE ${_sb_ppc_options})
    set(SB_HAVE_PAL_UK ON CACHE INTERNAL "ppc-pal-uk is linked")
    message(STATUS "PAL (English, UK) release: linked (ppc-pal-uk/)")
else()
    set(SB_HAVE_PAL_UK OFF CACHE INTERNAL "ppc-pal-uk is linked")
    message(STATUS "PAL (English, UK) release: not linked (no ppc-pal-uk/, or SB_PAL_UK=OFF)")
endif()
