/**
 * @file src/prof.h
 * @brief Profiling zones + debug log for wool (inherited loom rules).
 *
 * Usage (C has no RAII, so zones are an explicit begin/end pair inside a block):
 *
 *     { WOOL_ZONE("smoke_advect"); ...work...; WOOL_ZONE_END(); }
 *
 * The macros expand to TracyC zone calls when the build has WOOL_TRACY defined
 * (CMake option WOOL_TRACY, default ON — the Tracy submodule builds only the
 * client library, and zones are near-zero-cost until a profiler connects).
 * With WOOL_TRACY off they compile to nothing, so hot loops stay clean.
 *
 * --- debug log ---------------------------------------------------------------
 * STANDING RULE (inherited from loom AGENTS.md §8.1, restated in wool's
 * AGENTS.md): all wool diagnostic output goes to `wool-debug.log` NEXT TO THE
 * RUNNING BINARY (e.g. build/linux-Release/wool-debug.log), truncated at
 * process start and flushed per line so a hang or SIGKILL never loses the
 * tail. Override with WOOL_LOG=<path>. Errors are additionally written to
 * stderr (WOOL_ERR). High-volume lines ([perf], [stats]) are file-only so an
 * IDE console pipe can never block the loop. The file is gitignored. Open once
 * from main() via wool_log_open().
 */
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#if defined(_WIN32)
    #include <windows.h>
    /* windows.h macros collide with field.h's enum names and locals:
     * near/far (minwindef.h) and TRANSPARENT/OPAQUE/ERROR (wingdi.h).
     * TUs may include this header before field.h, so undefining right
     * after the include keeps both include orders safe (loom editor.h
     * pattern). */
    #undef near
    #undef far
    #undef TRANSPARENT
    #undef OPAQUE
    #undef ERROR
#else
    #include <unistd.h>
#endif

[[maybe_unused]] static FILE* wool_log_fp = nullptr;

/** @brief Open the debug log (once): WOOL_LOG=<path> wins, else
 *         `<dir of the wool executable>/wool-debug.log`, truncated. */
[[maybe_unused]] static inline void wool_log_open(const char* argv0) {
    if (wool_log_fp) return;
    char path[1024];
    const char* env = getenv("WOOL_LOG");
    if (env && env[0]) {
        snprintf(path, sizeof path, "%s", env);
    } else {
        size_t len = 0;
#if defined(_WIN32)
        DWORD n = GetModuleFileNameA(nullptr, path, (DWORD)sizeof path);
        len = (n > 0 && n < sizeof path) ? (size_t)n : 0;
        while (len > 0 && path[len - 1] != '\\' && path[len - 1] != '/') --len;
#else
        const ssize_t r = readlink("/proc/self/exe", path, sizeof path - 1);
        if (r > 0) {
            path[r] = '\0';
            len = (size_t)r;
            while (len > 0 && path[len - 1] != '/') --len;
        }
#endif
        snprintf(path + len, sizeof path - len, "wool-debug.log");
    }
    wool_log_fp = fopen(path, "w");
    if (wool_log_fp) {
        const time_t t = time(nullptr);
        fprintf(wool_log_fp,
                "# wool debug log — %s# argv0=%s  WOOL_PERF=%d WOOL_TRACY=%d renderer=%s\n"
                "# log path: %s\n",
                ctime(&t), argv0 ? argv0 : "?",
#if defined(WOOL_PERF)
                1,
#else
                0,
#endif
#if defined(WOOL_TRACY)
                1,
#else
                0,
#endif
#if defined(WOOL_RENDERER_VULKAN)
                "vulkan",
#elif defined(WOOL_RENDERER_OPENGL)
                "opengl",
#else
                "?",
#endif
                path);
        fflush(wool_log_fp);
    } else {
        fprintf(stderr, "[wool] cannot open debug log %s — logging to stderr only\n", path);
    }
}

/** @brief Diagnostic line -> debug log file only (flushed per line). */
#define WOOL_LOG(...) do { \
    if (wool_log_fp) { fprintf(wool_log_fp, __VA_ARGS__); fflush(wool_log_fp); } \
} while (0)

/** @brief Error/warning -> stderr AND the debug log file. */
#define WOOL_ERR(...) do { \
    fprintf(stderr, __VA_ARGS__); \
    if (wool_log_fp) { fprintf(wool_log_fp, __VA_ARGS__); fflush(wool_log_fp); } \
} while (0)

/* Verbose per-frame timing — file-only, compile-time WOOL_PERF builds only
 * (preset linux-release-perf / windows-release-perf), runtime knob
 * WOOL_PROFILE=1 for the periodic [prof] line. */
#if defined(WOOL_PERF)
    #define WOOL_PERF_LOG(...) do { \
        if (wool_log_fp) { fprintf(wool_log_fp, __VA_ARGS__); fputc('\n', wool_log_fp); fflush(wool_log_fp); } \
    } while (0)
#else
    #define WOOL_PERF_LOG(...) ((void)0)
#endif

#if defined(WOOL_TRACY)

    #include <tracy/TracyC.h>

    /* ___wool_zone_ctx is block-scoped, so nested zones in nested blocks and
     * sequential zones in sibling blocks are fine; two zones on one line are
     * not — keep one pair per line. */
    #define WOOL_ZONE(name)     TracyCZoneN( ___wool_zone_ctx, name, 1 )
    #define WOOL_ZONE_END()     TracyCZoneEnd( ___wool_zone_ctx )
    #define WOOL_FRAME_MARK()   TracyCFrameMark
    #define WOOL_PLOT(name, v)  TracyCPlotF( name, (double)(v) )
    #define WOOL_MESSAGE(t, n)  TracyCMessage( t, n )

#else

    #define WOOL_ZONE(name)     ((void)0)
    #define WOOL_ZONE_END()     ((void)0)
    #define WOOL_FRAME_MARK()   ((void)0)
    #define WOOL_PLOT(name, v)  ((void)0)
    #define WOOL_MESSAGE(t, n)  ((void)0)

#endif
