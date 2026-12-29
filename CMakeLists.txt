cmake_minimum_required(VERSION 3.21)

# Default to Clang unless the user explicitly overrides the compiler.
if(NOT DEFINED CMAKE_C_COMPILER AND NOT DEFINED ENV{CC})
    find_program(CLANG_BIN clang)
    if(CLANG_BIN)
        set(CMAKE_C_COMPILER ${CLANG_BIN})
    endif()
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Choose the type of build." FORCE)
endif()

# CXX is required by the glslang submodule (shader compiler, built as a
# standalone tool). Engine code is C23 only — see AGENTS.md §2.
project(WOOL LANGUAGES C CXX)

# The standalone field GUI library: header-only, backend-free (no Vulkan /
# OpenGL / GLFW), used by wool for its whole UI (viewport + effect rack).
# Its include dir exposes the repo root ("field/…", "plane/…", "s7/…") as a
# SYSTEM interface: submodule headers are exempt from the -Werror baseline,
# while wool's own src/*.h — reached through quoted includes relative to the
# including file, never through this path — stay fully checked.
add_library(field INTERFACE)
target_include_directories(field SYSTEM INTERFACE ${CMAKE_SOURCE_DIR})

# manifold — the voxel asset exchange format (submodule, consumed read-only):
# manifoldscm manifest parser, packed .manifold container reader, validator,
# PLANE layer decoder. Wool's preview scene loads its authored voxel prop
# through this format.
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/manifold/include/manifold.h")
    message(FATAL_ERROR
        "Submodule 'manifold' is not initialized. Run: git submodule update --init --recursive")
endif()
add_library(manifold STATIC
    manifold/src/manifoldscm.c
    manifold/src/plane.c
    manifold/src/manifold.c
    cmake/msvc_compat.c          # strndup shim for the MSVC CRT (see header)
)
target_include_directories(manifold SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/manifold/include)
set_target_properties(manifold PROPERTIES
    C_STANDARD 23
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS ON
)
# The submodule calls POSIX strndup, undeclared in the MSVC CRT — force-include
# the compat declaration on Windows (no-op elsewhere via the _MSC_VER guard).
if(WIN32)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(manifold PRIVATE -include ${CMAKE_SOURCE_DIR}/cmake/msvc_compat.h)
    elseif(MSVC)
        target_compile_options(manifold PRIVATE /FI"${CMAKE_SOURCE_DIR}/cmake/msvc_compat.h")
    endif()
endif()

# Rendering backend selection: vulkan (default) or opengl. Both implement the
# same renderer_* interface (see field/backend/*.h). The opengl build renders
# the preview through the software overlay path (like loom's opengl build).
set(WOOL_RENDERER "vulkan" CACHE STRING "Rendering backend: vulkan or opengl")
set_property(CACHE WOOL_RENDERER PROPERTY STRINGS vulkan opengl)

# --- Third-party dependencies (git submodules under third_party/) -----------
# All deps are built from source — no system SDK required.
# Initialize with: git submodule update --init --recursive

function(wool_require_submodule path)
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/${path}/CMakeLists.txt")
        message(FATAL_ERROR
            "Submodule '${path}' is not initialized. Run: git submodule update --init --recursive")
    endif()
endfunction()

# SDL3 — windowing, input, GPU device abstraction (inherited loom rule, AGENTS.md §2).
wool_require_submodule("third_party/SDL3")
set(SDL_SHARED OFF CACHE BOOL "Build SDL3 as shared library" FORCE)
set(SDL_STATIC ON  CACHE BOOL "Build SDL3 as static library" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS      OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES   OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL    OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/SDL3)
# Provides: SDL3::SDL3 (alias for SDL3-static)

# s7 Scheme interpreter (drives the effect-rack layout via field/field_s7.h).
# Submodule pinned identically to loom; compiled from a configure-time patched
# copy in the build dir (C23/MSVC-clang fixes) — see cmake/s7.cmake.
include(cmake/s7.cmake)
find_package(Threads REQUIRED)

if(WOOL_RENDERER STREQUAL "opengl")
    find_package(OpenGL REQUIRED)
    set(RENDERER_SYS_INCLUDES ${OPENGL_INCLUDE_DIRS})
    set(RENDERER_LIBS ${OPENGL_LIBRARIES})
    set(RENDERER_DEFS WOOL_RENDERER_OPENGL)
    message(STATUS "Renderer: OpenGL 3.3 Core (preview meshes via the software overlay)")

elseif(WOOL_RENDERER STREQUAL "vulkan")
    # Vulkan-Headers — header-only, provides Vulkan::Headers target.
    wool_require_submodule("third_party/Vulkan-Headers")
    add_subdirectory(third_party/Vulkan-Headers)

    # Vulkan-Loader — provides the `vulkan` library (Vulkan::Loader alias).
    # SDL3 creates the window, but still creates the VkSurfaceKHR through the
    # loader, so on Linux the loader MUST build the platform WSI surface
    # extensions (VK_KHR_wayland_surface / VK_KHR_xcb_surface /
    # VK_KHR_xlib_surface) — without them SDL_CreateWindow fails with
    # "Installed Vulkan doesn't implement the VK_KHR_wayland_surface extension".
    wool_require_submodule("third_party/Vulkan-Loader")
    set(BUILD_TESTS                 OFF CACHE BOOL "" FORCE)
    set(LOADER_CODEGEN              OFF CACHE BOOL "" FORCE)
    set(VULKAN_HEADERS_INSTALL_DIR  "" CACHE PATH "" FORCE)
    set(BUILD_WSI_DIRECTFB_SUPPORT  OFF CACHE BOOL "" FORCE)
    if(WIN32)
        # The win32 surface stays enabled (loader default); the rest is unneeded.
        set(BUILD_WSI_XCB_SUPPORT       OFF CACHE BOOL "" FORCE)
        set(BUILD_WSI_XLIB_SUPPORT      OFF CACHE BOOL "" FORCE)
        set(BUILD_WSI_XLIB_XRANDR_SUPPORT OFF CACHE BOOL "" FORCE)
        set(BUILD_WSI_WAYLAND_SUPPORT    OFF CACHE BOOL "" FORCE)
    else()
        # Wayland WSI has no build-time dependency (vulkan_wayland.h only
        # forward-declares wl_* structs; the loader dlopens libwayland-client
        # at runtime), so always build it. XCB/Xlib WSI need their dev
        # packages at build time — enable only when pkg-config finds them.
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(WOOL_WSI_XCB QUIET xcb)
            pkg_check_modules(WOOL_WSI_X11 QUIET x11)
        endif()
        set(BUILD_WSI_WAYLAND_SUPPORT ON CACHE BOOL "" FORCE)
        if(WOOL_WSI_XCB_FOUND)
            set(BUILD_WSI_XCB_SUPPORT ON CACHE BOOL "" FORCE)
        else()
            set(BUILD_WSI_XCB_SUPPORT OFF CACHE BOOL "" FORCE)
        endif()
        if(WOOL_WSI_X11_FOUND)
            set(BUILD_WSI_XLIB_SUPPORT ON CACHE BOOL "" FORCE)
        else()
            set(BUILD_WSI_XLIB_SUPPORT OFF CACHE BOOL "" FORCE)
        endif()
        set(BUILD_WSI_XLIB_XRANDR_SUPPORT OFF CACHE BOOL "" FORCE)
    endif()
    add_subdirectory(third_party/Vulkan-Loader)

    # glslang — provides the glslang-standalone executable (glslangValidator)
    # used at build time to compile GLSL → SPIR-V.
    wool_require_submodule("third_party/glslang")
    set(ENABLE_GLSLANG_BINARIES ON  CACHE BOOL "" FORCE)
    set(ENABLE_GLSLANG_TESTS   OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING           OFF CACHE BOOL "" FORCE)
    set(BUILD_EXTERNAL          OFF CACHE BOOL "" FORCE)
    set(ENABLE_HLSL             OFF CACHE BOOL "" FORCE)
    set(ENABLE_OPT              OFF CACHE BOOL "" FORCE)
    set(ENABLE_PCH               OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/glslang)

    set(RENDERER_LIBS Vulkan::Loader Vulkan::Headers)
    set(RENDERER_DEFS WOOL_RENDERER_VULKAN)

    # Compile GLSL shaders to SPIR-V at build time using the glslang binary
    # built from the submodule. The backend #embeds the layer/line .spv files;
    # wool's preview pipeline #embeds mesh/shadow/overlay/spark/smoke .spv.
    set(SHADER_DIR ${CMAKE_SOURCE_DIR}/shaders)
    set(SHADER_SOURCES
        ${SHADER_DIR}/layer.vert
        ${SHADER_DIR}/layer.frag
        ${SHADER_DIR}/line.vert
        ${SHADER_DIR}/line.frag
        ${SHADER_DIR}/mesh.vert
        ${SHADER_DIR}/mesh.frag
        ${SHADER_DIR}/shadow.vert
        ${SHADER_DIR}/overlay.vert
        ${SHADER_DIR}/overlay.frag
        ${SHADER_DIR}/spark.vert
        ${SHADER_DIR}/spark.frag
        ${SHADER_DIR}/smoke.vert
        ${SHADER_DIR}/smoke.frag
    )
    set(SHADER_OUTPUTS "")
    foreach(SHADER ${SHADER_SOURCES})
        get_filename_component(SHADER_NAME ${SHADER} NAME)
        set(SPV_OUTPUT ${SHADER_DIR}/${SHADER_NAME}.spv)
        add_custom_command(
            OUTPUT ${SPV_OUTPUT}
            COMMAND $<TARGET_FILE:glslang-standalone> -V ${SHADER} -o ${SPV_OUTPUT}
            DEPENDS ${SHADER} glslang-standalone
            VERBATIM
            COMMENT "Compiling shader ${SHADER_NAME} to SPIR-V"
        )
        list(APPEND SHADER_OUTPUTS ${SPV_OUTPUT})
    endforeach()
    add_custom_target(shaders ALL DEPENDS ${SHADER_OUTPUTS})
    message(STATUS "Renderer: Vulkan (shaders via glslang submodule)")

else()
    message(FATAL_ERROR "Unknown WOOL_RENDERER: '${WOOL_RENDERER}'. Use 'vulkan' or 'opengl'.")
endif()

# Tracy profiler client (inherited loom rule, AGENTS.md §2). The root CMakeLists
# of the submodule builds only the TracyClient library; zones in src/ compile
# to no-ops unless WOOL_TRACY is ON.
set(WOOL_TRACY ON CACHE BOOL "Build with TracyC profiler zones")
if(WOOL_TRACY)
    wool_require_submodule("third_party/tracy")
    set(TRACY_ENABLE   ON  CACHE BOOL "" FORCE)
    set(TRACY_ON_DEMAND OFF CACHE BOOL "" FORCE)
    # system tracing pulls in <atomic> copy-init that some toolchains reject; we
    # only need zones/plots/frame marks
    set(TRACY_NO_SYSTEM_TRACING ON CACHE BOOL "" FORCE)
    add_subdirectory(third_party/tracy)
endif()

# The wool app: single translation unit (main.c includes src/*.h), header-only
# style like the field library itself.
add_executable(wool main.c)

# Data-level tests (small TU — the fast iteration loop for the effect table,
# curves, smoke tile and PLANE IO; visual checks live in `wool --headless`).
add_executable(wool-tests tests/test_wool.c)

foreach(t wool wool-tests)
    set_target_properties(${t} PROPERTIES
        C_STANDARD 23
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS ON
    )
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        # warnings-as-errors baseline (AGENTS.md milestone 1 rule)
        target_compile_options(${t} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(MSVC)
        target_compile_options(${t} PRIVATE /W4 /WX)
    endif()
    if(WIN32)
        target_compile_definitions(${t} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
endforeach()

if(WOOL_RENDERER STREQUAL "vulkan" AND WIN32)
    # The loader target is SHARED: wool.exe imports vulkan-1.dll at load time.
    # Copy it next to the exe so the script-built binary also runs on machines
    # without a system-wide Vulkan runtime (System32 vulkan-1.dll).
    add_custom_command(TARGET wool POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:vulkan> $<TARGET_FILE_DIR:wool>
        COMMENT "Copying vulkan-1.dll next to wool.exe")
endif()

# Runtime assets (the authored .manifold prop) live in the repo's assets/ and
# are loaded from <exe-dir>/assets/... — copy them next to the binary so a
# fresh build runs without manual steps. The 3D noise volume is NOT here: it is
# generated on first run into <exe-dir>/assets/noise3d when missing.
if(EXISTS "${CMAKE_SOURCE_DIR}/assets")
    add_custom_command(TARGET wool POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:wool>/assets"
        COMMENT "Copying assets/ next to wool")
endif()

target_compile_definitions(wool PRIVATE ${RENDERER_DEFS} FIELD_PLATFORM_SDL3)

if(WOOL_TRACY)
    target_compile_definitions(wool PRIVATE WOOL_TRACY)
endif()

if(WOOL_RENDERER STREQUAL "vulkan")
    add_dependencies(wool shaders)
endif()

if(RENDERER_SYS_INCLUDES)
    target_include_directories(wool SYSTEM PRIVATE ${RENDERER_SYS_INCLUDES})
endif()

# Third-party include directories are added as SYSTEM on the consuming targets,
# exempting submodule headers from the -Werror baseline that wool's own
# translation units keep in full (wool's src/*.h never resolve through these).
if(WOOL_RENDERER STREQUAL "vulkan")
    target_include_directories(wool SYSTEM PRIVATE
        ${CMAKE_SOURCE_DIR}/third_party/Vulkan-Headers/include)
endif()
if(WOOL_TRACY)
    target_include_directories(wool SYSTEM PRIVATE
        ${CMAKE_SOURCE_DIR}/third_party/tracy/profiler/src)
endif()
target_include_directories(wool SYSTEM PRIVATE
    $<TARGET_PROPERTY:SDL3::SDL3,INTERFACE_INCLUDE_DIRECTORIES>)

set(WOOL_LIBS field manifold s7 ${RENDERER_LIBS} SDL3::SDL3 Threads::Threads)
if(WOOL_TRACY)
    list(APPEND WOOL_LIBS Tracy::TracyClient)
endif()
target_link_libraries(wool ${WOOL_LIBS})
target_link_libraries(wool-tests field manifold s7)

# Platform system libraries: m (math) and dl (dynamic loading) are Unix-only;
# on Windows both are part of the CRT / kernel32.
if(NOT WIN32)
    target_link_libraries(wool m dl)
    target_link_libraries(wool-tests m)
endif()

if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(wool PRIVATE
        $<$<CONFIG:Debug>:-O0 -g>
        $<$<CONFIG:Release>:-O3>
    )
elseif(MSVC)
    target_compile_options(wool PRIVATE
        $<$<CONFIG:Debug>:/Od /Zi>
        $<$<CONFIG:Release>:/O2>
    )
endif()

# --- Utilities ----------------------------------------------------------------
# make_prop — standalone authoring tool: generate wool's demo voxel prop
# (assets/prop/crystal.manifold) deterministically from a fixed seed and
# self-validate the written asset with the manifold library before exit 0.
# The utility/ directory is optional (local tooling) — only add the target
# when the source is there, so the build works without it.
if(EXISTS "${CMAKE_SOURCE_DIR}/utility/make_prop.c")
add_executable(make_prop utility/make_prop.c)
set_target_properties(make_prop PROPERTIES
    C_STANDARD 23
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS ON
)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(make_prop PRIVATE -Wall -Wextra -Wpedantic -Werror)
elseif(MSVC)
    target_compile_options(make_prop PRIVATE /W4 /WX)
endif()
# make_prop also links the (header-only) field target purely for its SYSTEM
# repo-root include path: src/wfield.h includes "plane/plane.h".
if(WIN32)
    target_compile_definitions(make_prop PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(make_prop field manifold)
else()
    target_link_libraries(make_prop field manifold m)
endif()
endif()

# WOOL_PERF=ON — verbose [perf] logging into wool-debug.log: per-frame phase
# totals and the effect-layer timings (smoke advect, raymarch, spark eval).
# Compile-time switch, off by default; complements the runtime knob
# WOOL_PROFILE=1 (periodic [prof] line).
option(WOOL_PERF "Verbose perf logging in wool" OFF)
if(WOOL_PERF)
    target_compile_definitions(wool PRIVATE WOOL_PERF)
endif()
