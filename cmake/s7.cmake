# s7 Scheme interpreter — git submodule (fieldeffects/s7), pinned at
# c0c59cbd35d7c5f92a23b3df33509c268bf15aa8 (identical to loom's pin), the commit
# the former vendored copy was taken from. Upstream at that pin predates
# C23-on-MSVC-clang, so the raw submodule does not compile with this project's
# toolchain (clang --target=x86_64-pc-windows-msvc -std=gnu23):
#   * s7.h redefines `bool` as unsigned char under _MSC_VER; in C23 bool is a
#     keyword and pointer-to-bool assignments become hard -Wint-conversion
#     errors in s7.c.
#   * s7.c enables WITH_C_LOADER under _MSC_VER, which #includes <dlfcn.h> —
#     not available on the MSVC CRT.
# Instead of dirtying the submodule worktree, generate a configure-time patched
# copy into the build dir and compile that (same philosophy as the manifold
# strndup shim, cmake/msvc_compat.c). If the submodule pin is ever bumped, the
# anchors below may stop matching — the FATAL_ERRORs make that loud at configure
# time instead of producing a confusing compile failure.
set(WOOL_S7_PIN "c0c59cbd35d7c5f92a23b3df33509c268bf15aa8")
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/s7/s7.c")
    message(FATAL_ERROR
        "Submodule 's7' is not initialized. Run: git submodule update --init --recursive")
endif()

set(WOOL_S7_PATCH_DIR "${CMAKE_BINARY_DIR}/s7-patched")

file(READ "${CMAKE_SOURCE_DIR}/s7/s7.h" WOOL_S7_H)
string(REPLACE
    "#ifndef _MSC_VER"
    "#if !defined(_MSC_VER) || (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L)\n  /* wool patch: under _MSC_VER + C23 (clang windows-msvc target) bool is a keyword; do not redefine it. */"
    WOOL_S7_H_PATCHED "${WOOL_S7_H}")
if(WOOL_S7_H_PATCHED STREQUAL WOOL_S7_H)
    message(FATAL_ERROR
        "s7 pin changed (expected ${WOOL_S7_PIN}): s7.h anchor not found; update cmake/s7.cmake")
endif()

file(READ "${CMAKE_SOURCE_DIR}/s7/s7.c" WOOL_S7_C)
string(REPLACE
    "#if (WITH_GCC && (!__MINGW32__) && (!__CYGWIN__)) || defined(__TINYC__)"
    "#if (WITH_GCC && (!__MINGW32__) && (!__CYGWIN__) && (!_MSC_VER)) || defined(__TINYC__) /* wool patch: no dlfcn.h on the MSVC CRT */"
    WOOL_S7_C_PATCHED "${WOOL_S7_C}")
if(WOOL_S7_C_PATCHED STREQUAL WOOL_S7_C)
    message(FATAL_ERROR
        "s7 pin changed (expected ${WOOL_S7_PIN}): s7.c anchor not found; update cmake/s7.cmake")
endif()

file(MAKE_DIRECTORY "${WOOL_S7_PATCH_DIR}/s7")
file(WRITE "${WOOL_S7_PATCH_DIR}/s7/s7.h" "${WOOL_S7_H_PATCHED}")
file(WRITE "${WOOL_S7_PATCH_DIR}/s7/s7.c" "${WOOL_S7_C_PATCHED}")

# s7.c is third-party code: it is compiled as its own static library with a
# plain warning set (NOT the project's -Werror baseline — the app targets keep
# -Werror for wool's own code only; third-party headers are exempted via SYSTEM
# include dirs at link time).
add_library(s7core STATIC "${WOOL_S7_PATCH_DIR}/s7/s7.c")
set_target_properties(s7core PROPERTIES
    C_STANDARD 23
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS ON
)
target_include_directories(s7core PRIVATE "${WOOL_S7_PATCH_DIR}")
# The patched header must win over the repo-root copy for s7.c itself as well:
# force-include it before anything else (include guard makes the later
# #include "s7.h" inside s7.c a no-op).
target_compile_options(s7core PRIVATE "-include" "${WOOL_S7_PATCH_DIR}/s7/s7.h")
if(NOT WIN32)
    target_compile_definitions(s7core PRIVATE _GNU_SOURCE)
endif()
if(NOT MSVC)
    target_compile_options(s7core PRIVATE -w)   # third-party: silence entirely
endif()
if(NOT WIN32)
    target_link_libraries(s7core PRIVATE m dl)
endif()

# Consumer-facing interface: links the prebuilt interpreter and force-includes
# the patched s7.h in every TU that links s7. field/field_s7.h does
# #include "s7/s7.h", which resolves against the repo root (on the include
# stack) before any -I path, so an include-dir overlay cannot win. Force-
# including the patched header works because s7.h has a classic S7_H include
# guard: the later "s7/s7.h" include becomes a no-op and all TUs see the
# patched copy.
add_library(s7 INTERFACE)
target_link_libraries(s7 INTERFACE s7core)
target_compile_options(s7 INTERFACE "-include" "${WOOL_S7_PATCH_DIR}/s7/s7.h")

# On glibc, the force-included patched s7.h pulls in <stdint.h> (and thus
# features.h) before s7.c's own `#define _GNU_SOURCE` at line ~367 takes
# effect, so <stdlib.h> never declares qsort_r and s7.c fails with "use of
# undeclared identifier 'qsort_r'". Define it on the command line instead —
# before any header is included in any TU that links s7. No-op on Windows.
if(NOT WIN32)
    target_compile_definitions(s7 INTERFACE _GNU_SOURCE)
endif()
