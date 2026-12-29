/**
 * @file main.c
 * @brief wool — standalone effect-authoring tool entry point.
 *
 *   wool                interactive effect lab (SDL3 window + field GUI +
 *                       loom-model preview renderer)
 *   wool --headless     self-test: UI + scene + fixed-seed effect trigger +
 *                       software render to wool_headless.ppm (no window)
 *   wool-tests (CMake target) — data-level tests (tests/test_wool.c)
 */
#include <stdlib.h>
#include <string.h>
#include "src/wool_app.h"

int main(int argc, char** argv) {
    /* unbuffered stdout: a crash mid-run must not swallow diagnostics */
    setvbuf(stdout, NULL, _IONBF, 0);
    /* Debug log (AGENTS.md §8.1): wool-debug.log next to this binary, truncated
     * per run, flushed per line. WOOL_LOG=<path> overrides the location. */
    wool_log_open(argc > 0 ? argv[0] : "wool");
    /* Debug hook: WOOL_WIN=WxH overrides the window size (testing). */
    uint32_t w = WOOL_WIDTH, h = WOOL_HEIGHT;
    const char* sz = getenv("WOOL_WIN");
    if (sz) sscanf(sz, "%u,%u", &w, &h);
    if (argc > 1 && strcmp(argv[1], "--headless") == 0)
        return wool_headless(w, h);
    return wool_run(w, h);
}
