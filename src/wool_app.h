/**
 * @file src/wool_app.h
 * @brief wool's run loop + headless mode. main.c includes this header.
 *
 * Modes:
 *   wool                interactive (SDL3 window + Vulkan preview; falls
 *                       back to the software overlay without a GPU)
 *   wool --headless     no window: fixed-seed scene + trigger + checks +
 *                       PPM captures (wool_headless.ppm at the blast peak,
 *                       wool_headless_smoke.ppm late in the smoke)
 *
 * Debug hooks (env): WOOL_WIN=WxH, WOOL_LOG=<path>, WOOL_PROFILE=1,
 *   WOOL_TEST_QUIT_AT=<frame>, WOOL_DUMP_FRAME=<path>, WOOL_MESH_SW=1,
 *   WOOL_LOAD=<effect.scm>, WOOL_TRIGGER_AT=<sx,sy> (screen point, frame 5),
 *   WOOL_EFFECT=<name> (save/load file name under <exe>/effects/).
 */
#pragma once

#include "wool.h"

/* --- PPM ---------------------------------------------------------------------------- */

static inline int wool_write_ppm(const Frame* restrict f, const char* path) {
    FILE* fp = fopen(path, "wb");
    if (!fp) return -1;
    fprintf(fp, "P6\n%u %u\n255\n", f->width, f->height);
    for (uint32_t i = 0; i < f->width * f->height; ++i) {
        const uint32_t px = f->data[i];
        const uint8_t rgb[3] = {
            (uint8_t)((px >> 24) & 0xFF),
            (uint8_t)((px >> 16) & 0xFF),
            (uint8_t)((px >> 8) & 0xFF),
        };
        fwrite(rgb, 1, 3, fp);
    }
    fclose(fp);
    return 0;
}

/* --- the interactive app ------------------------------------------------------------- */

static inline int wool_run(uint32_t w, uint32_t h) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WOOL_ERR("[wool] startup %ux%u\n", w, h);
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        WOOL_ERR("[wool] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
#if defined(WOOL_RENDERER_OPENGL)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
#if defined(WOOL_RENDERER_OPENGL)
    flags |= SDL_WINDOW_OPENGL;
#else
    flags |= SDL_WINDOW_VULKAN;
#endif
    Wool ed;
    memset(&ed, 0, sizeof ed);
    ed.light.dx = 0.45f; ed.light.dy = -0.30f; ed.light.dz = 0.84f;
    ed.light.ambient = 0.30f;
    ed.light.intensity = 1.0f;
    wool_materials_default(ed.mats);
    ed.window = SDL_CreateWindow("wool — effect lab", (int)w, (int)h, flags);
    WOOL_ERR("[wool] window: %s\n", ed.window ? "ok" : SDL_GetError());
    if (!ed.window) { SDL_Quit(); return 1; }
#if defined(WOOL_RENDERER_OPENGL)
    SDL_GLContext glctx = SDL_GL_CreateContext(ed.window);
    if (!glctx) { WOOL_ERR("[wool] GL context failed: %s\n", SDL_GetError()); SDL_DestroyWindow(ed.window); SDL_Quit(); return 1; }
    SDL_GL_SetSwapInterval(1);
#endif
    wool_pump_events(&ed, 0);
    {
        int fw = 0, fh = 0;
        SDL_GetWindowSizeInPixels(ed.window, &fw, &fh);
        if (fw > 0 && fh > 0) { w = (uint32_t)fw; h = (uint32_t)fh; }
    }
    wool_build_ui(&ed, w, h);
    WOOL_ERR("[wool] build_ui returned\n");
    {
        /* WOOL_TERRAIN=1 — test hook: enable the terrain block (default OFF) */
        const char* envt = getenv("WOOL_TERRAIN");
        if (envt && envt[0] == '1') {
            ed.terrain_on = true;
            if (ed.sc_terrain) {
                ed.sc_terrain->value[CP_COARSE] = 1.0f;
                ed.sc_terrain->value[CP_FINE] = 0.0f;
                ed.sc_terrain->repaint = true;
            }
        }
    }
    effect_defaults(&ed.fx);
    snprintf(ed.fx.name, sizeof ed.fx.name, "%s", ed.effect_name);
    {
        /* Startup effect = the saved effects/<name>.scm when it exists, so
         * save -> exit -> launch restores exactly what was saved. WOOL_LOAD
         * overrides the path; effect_defaults is the fresh-install fallback.
         * Either way the rack widgets are pushed from ed->fx (inside
         * wool_fx_load, or explicitly in the fallback) — otherwise the widgets
         * keep their s7 defaults and poll_rack clobbers ed->fx on frame 1. */
        char path[1200];
        const char* env = getenv("WOOL_LOAD");
        if (env && env[0]) snprintf(path, sizeof path, "%s", env);
        else snprintf(path, sizeof path, "%s/%s.scm", ed.effects_dir, ed.effect_name);
        FILE* fp = fopen(path, "rb");
        if (fp) { fclose(fp); wool_fx_load(&ed, path); }
        else { wool_fx_push_widgets(&ed); wool_env_push_all(&ed); }
    }
    wool_noise_load(&ed);
    wool_scene_build(&ed);
    if (!renderer_init(&ed.renderer, RENDERER_WINDOW_SDL3(ed.window), w, h)) {
        WOOL_ERR("[wool] failed to initialize renderer backend\n");
        SDL_DestroyWindow(ed.window);
        SDL_Quit();
        return 1;
    }
    WOOL_ERR("[wool] renderer_init ok (%ux%u)\n", w, h);
    wool_upload_all(&ed);

    g_sw_wool = &ed;
#if defined(WOOL_RENDERER_VULKAN)
    const bool force_sw = getenv("WOOL_MESH_SW") != nullptr;
    if (!force_sw && preview_gpu_init(&ed.gpu, &ed.renderer, w, h)) {
        ed.use_gpu = true;
        WOOL_ERR("[wool] preview GPU path ready (Vulkan, MSAA x%d)\n", (int)ed.renderer.msaa_samples);
    } else {
        ed.use_gpu = false;
        WOOL_ERR("[wool] preview GPU path unavailable — software overlay\n");
    }
    if (!ed.use_gpu) wool_viewport_mesh_sw = wool_sw_overlay;
#else
    wool_viewport_mesh_sw = wool_sw_overlay;
#endif

    int refresh = 60;
    {
        SDL_DisplayID disp = SDL_GetDisplayForWindow(ed.window);
        const SDL_DisplayMode* dm = SDL_GetCurrentDisplayMode(disp);
        if (dm && dm->refresh_rate > 0.0f) refresh = (int)dm->refresh_rate + 0.5f;
    }
    const double frame_interval = 1.0 / (double)refresh;
    double next_frame = wool_now() + frame_interval;
    double fps_t0 = wool_now();
    int fps_frames = 0;
    int frame_no = 0;

    while (!ed.quit) {
        WOOL_FRAME_MARK();
        const double iter_t0 = wool_now();
        (void)iter_t0;
#if defined(WOOL_PERF)
        double pf_pump = 0, pf_mid = 0, pf_draw = 0, pf_fx = 0, pf_begin = 0, pf_upload = 0, pf_mesh = 0, pf_pass = 0, pf_present = 0;
        const double pump_t0 = wool_now();
#endif
        const bool had_work = ed.input_dirty || ed.field->repaint || ed.pending_w != 0 || wool_fx_any_alive(&ed);
        /* OPT: always wait until the next frame deadline (SDL_WaitEventTimeout
         * still wakes immediately on input). The old fixed 100 ms sleep when
         * idle capped the idle loop at ~10 fps and added 100 ms input latency. */
        {
            const double wait = next_frame - wool_now();
            wool_pump_events(&ed, wait > 0.0 ? (int)(wait * 1000.0) + 1 : 0);
        }
        (void)had_work;
#if defined(WOOL_PERF)
        pf_pump = (wool_now() - pump_t0) * 1e3;
        const double mid_t0 = wool_now();
#endif
        wool_apply_pending_resize(&ed);
        wool_poll_sidebar(&ed);
        wool_poll_rack(&ed);
        wool_sync_readouts(&ed);
        {
            WOOL_ZONE("effect_step");
#if defined(WOOL_PERF)
            const double fx_t0 = wool_now();
#endif
            wool_effect_step(&ed, (float)frame_interval);
            WOOL_ZONE_END();
#if defined(WOOL_PERF)
            pf_fx = (wool_now() - fx_t0) * 1e3;
#endif
        }
        field_new_frame(ed.field);
        ++frame_no;
        {
            const char* qa = getenv("WOOL_TEST_QUIT_AT");
            if (qa && frame_no == atoi(qa)) ed.quit = true;
        }
        {
            /* WOOL_RESIZE_AT=<frame>:<WxH> — test hook: resize the window at a frame */
            const char* ra = getenv("WOOL_RESIZE_AT");
            if (ra) {
                int fr = 0, rw = 0, rh = 0;
                if (sscanf(ra, "%d:%dx%d", &fr, &rw, &rh) == 3 && frame_no == fr && rw > 0 && rh > 0) {
                    ed.pending_w = (uint32_t)rw; ed.pending_h = (uint32_t)rh;
                }
            }
        }
        if (frame_no == 5) {
            const char* ta = getenv("WOOL_TRIGGER_AT");
            if (ta) {
                int cx = 0, cy = 0;
                if (sscanf(ta, "%d,%d", &cx, &cy) == 2) {
                    WoolHit hit;
                    if (wool_pick_at(&ed, cx, cy, &hit)) wool_trigger(&ed, hit.px, hit.py, hit.pz);
                }
            }
        }
        const bool active = ed.input_dirty || ed.field->repaint || wool_fx_any_alive(&ed);
        ed.input_dirty = false;
        if (!active) {
            fps_frames = 0;
            fps_t0 = wool_now();
            next_frame = wool_now() + frame_interval;   /* keep the idle poll at refresh rate */
            continue;
        }
        const bool scene = ed.field->repaint;
        double t_draw = 0;
        if (scene) {
            WOOL_ZONE("field_draw_scene");
            const double t0 = wool_now();
            field_draw_scene(ed.field);
            t_draw = wool_now() - t0;
            WOOL_ZONE_END();
        }
#if defined(WOOL_PERF)
        pf_mid = (wool_now() - mid_t0) * 1e3;
        pf_draw = t_draw * 1e3;
#endif
        uint32_t image_index;
        {
            WOOL_ZONE("renderer_begin_frame");
#if defined(WOOL_PERF)
            const double pb0 = wool_now();
#endif
            const bool ok = renderer_begin_frame(&ed.renderer, &image_index);
            WOOL_ZONE_END();
#if defined(WOOL_PERF)
            pf_begin = (wool_now() - pb0) * 1e3;
#endif
            if (!ok) {
                int fw2 = 0, fh2 = 0;
                SDL_GetWindowSizeInPixels(ed.window, &fw2, &fh2);
                if (fw2 > 0 && fh2 > 0) { ed.pending_w = (uint32_t)fw2; ed.pending_h = (uint32_t)fh2; }
                wool_apply_pending_resize(&ed);
                continue;
            }
        }
        if (scene) {
            WOOL_ZONE("upload_dirty");
#if defined(WOOL_PERF)
            const double pu0 = wool_now();
#endif
            wool_upload_dirty(&ed);
            WOOL_ZONE_END();
#if defined(WOOL_PERF)
            pf_upload = (wool_now() - pu0) * 1e3;
#endif
        }
#if defined(WOOL_RENDERER_VULKAN)
        if (ed.use_gpu) {
            WOOL_ZONE("preview_gpu_frame");
#if defined(WOOL_PERF)
            const double pm0 = wool_now();
#endif
            ViewTrig vt;
            wool_viewport_trig(ed.viewport, &vt);
            WoolCam cam;
            wool_cam_from_trig(&cam, &vt, ed.field->width, ed.field->height);
            preview_gpu_frame(&ed.gpu, &ed.renderer, &cam, &ed.light, ed.points, ed.point_count,
                              ed.mats, &ed.world_mesh,
                              &ed.fx, ed.inst, ed.inst_count,
                              (uint32_t)(ed.viewport_node - ed.field->node));
            WOOL_ZONE_END();
#if defined(WOOL_PERF)
            pf_mesh = (wool_now() - pm0) * 1e3;
#endif
        }
#endif
        {
            WOOL_ZONE("render_pass");
#if defined(WOOL_PERF)
            const double pp0 = wool_now();
#endif
            renderer_begin_render(&ed.renderer, image_index);
            renderer_draw_layer(&ed.renderer, R_LAYER_BG);
            renderer_draw_layer(&ed.renderer, R_LAYER_NG);
#if defined(WOOL_RENDERER_VULKAN)
            if (ed.use_gpu)
                preview_gpu_draw(&ed.gpu, &ed.renderer,
                                 (uint32_t)(ed.viewport_node - ed.field->node));
#endif
            renderer_draw_layer(&ed.renderer, R_LAYER_FG);
            renderer_draw_layer(&ed.renderer, R_LAYER_TL);
            if (ed.field->staging)
                renderer_draw_layer(&ed.renderer, R_LAYER_ST);
            WOOL_ZONE_END();
#if defined(WOOL_PERF)
            pf_pass = (wool_now() - pp0) * 1e3;
#endif
        }
        {
            WOOL_ZONE("present");
#if defined(WOOL_PERF)
            const double pr0 = wool_now();
#endif
            renderer_end_frame(&ed.renderer, image_index);
            WOOL_ZONE_END();
#if defined(WOOL_PERF)
            pf_present = (wool_now() - pr0) * 1e3;
#endif
            if (frame_no == 1)
                WOOL_ERR("[wool] first frame presented\n");
        }
        next_frame = wool_now() + frame_interval;
        ++fps_frames;
        {
            const double now = wool_now();
            if (now - fps_t0 >= 0.5) {
                char buf[64];
                const double fps = (double)fps_frames / (now - fps_t0);
                snprintf(buf, sizeof buf, "FPS %.0f", fps);
                if (ed.fps_box) field_set_text_data(ed.fps_box, buf);
                snprintf(buf, sizeof buf, "TRIS %u FX %s SMK %.0f", ed.world_mesh.tri_count,
                         ed.play.active ? "ON" : "--",
                         wool_fx_mass(&ed));
                if (ed.stats_box) field_set_text_data(ed.stats_box, buf);
                if (ed.sc_name) field_set_text_data(ed.sc_name, ed.effect_name);
#if defined(WOOL_RENDERER_VULKAN)
                const int gpu_flag = (int)ed.use_gpu;
#else
                const int gpu_flag = 0;
#endif
                WOOL_LOG("[stats] FPS %.0f  TRIS %u  FX %s  SMOKE-MASS %.1f  GPU %d\n",
                         fps, ed.world_mesh.tri_count, ed.play.active ? "ON" : "--",
                         wool_fx_mass(&ed), gpu_flag);
                ed.field->repaint = true;
                fps_frames = 0;
                fps_t0 = now;
            }
        }
        {
            const char* p = getenv("WOOL_DUMP_FRAME");
            if (p) {
                Frame out;
                field_frame_init(&out, ed.field->width, ed.field->height);
                field_composite(ed.field, &out, 0, 0);
                if (wool_write_ppm(&out, p) == 0)
                    WOOL_ERR("[wool] dumped frame to %s\n", p);
                field_frame_flush(&out);
            }
#if defined(WOOL_RENDERER_VULKAN)
            /* WOOL_DUMP_GPU=<path>: read back the PRESENTED swapchain image (the
             * field-layer dump above can never show the GPU mesh overlay). */
            const char* gp = getenv("WOOL_DUMP_GPU");
            if (gp && ed.use_gpu) {
                RendererContext* rc = &ed.renderer;
                VkDevice dev = rc->device;
                const uint32_t iw = rc->swapchain_extent.width, ih = rc->swapchain_extent.height;
                VkBuffer rb = VK_NULL_HANDLE; VkDeviceMemory rbm = VK_NULL_HANDLE; void* rmap = nullptr;
                VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                    .size = (VkDeviceSize)iw * ih * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
                if (vkCreateBuffer(dev, &bi, nullptr, &rb) == VK_SUCCESS) {
                    VkMemoryRequirements mr;
                    vkGetBufferMemoryRequirements(dev, rb, &mr);
                    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                        .allocationSize = mr.size,
                        .memoryTypeIndex = vk_find_memory_type(rc->physical_device, mr.memoryTypeBits,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
                    if (ai.memoryTypeIndex != UINT32_MAX &&
                        vkAllocateMemory(dev, &ai, nullptr, &rbm) == VK_SUCCESS &&
                        vkBindBufferMemory(dev, rb, rbm, 0) == VK_SUCCESS &&
                        vkMapMemory(dev, rbm, 0, mr.size, 0, &rmap) == VK_SUCCESS) {
                        VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                            .commandPool = rc->command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
                        VkCommandBuffer c2;
                        if (vkAllocateCommandBuffers(dev, &cai, &c2) == VK_SUCCESS) {
                            vkBeginCommandBuffer(c2, &(VkCommandBufferBeginInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT });
                            VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .image = rc->swapchain_images[image_index],
                                .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                            vkCmdPipelineBarrier(c2, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
                            VkBufferImageCopy rg = { .bufferOffset = 0, .bufferRowLength = 0, .bufferImageHeight = 0,
                                .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                                .imageOffset = { 0, 0, 0 }, .imageExtent = { iw, ih, 1 } };
                            vkCmdCopyImageToBuffer(c2, rc->swapchain_images[image_index],
                                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &rg);
                            b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b.dstAccessMask = 0;
                            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                            b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                            vkCmdPipelineBarrier(c2, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                                 VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
                            vkEndCommandBuffer(c2);
                            vkQueueSubmit(rc->graphics_queue, 1, &(VkSubmitInfo){ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                .commandBufferCount = 1, .pCommandBuffers = &c2 }, VK_NULL_HANDLE);
                            vkQueueWaitIdle(rc->graphics_queue);
                            vkFreeCommandBuffers(dev, rc->command_pool, 1, &c2);
                            FILE* fp = fopen(gp, "wb");
                            if (fp) {
                                fprintf(fp, "P6\n%u %u\n255\n", iw, ih);
                                const uint8_t* px = (const uint8_t*)rmap;
                                for (uint32_t i = 0; i < iw * ih; ++i)
                                    fwrite(&px[i * 4], 1, 3, fp);
                                fclose(fp);
                                WOOL_ERR("[wool] dumped swapchain image to %s\n", gp);
                            }
                        }
                        vkUnmapMemory(dev, rbm);
                    }
                    vkDestroyBuffer(dev, rb, nullptr);
                    vkFreeMemory(dev, rbm, nullptr);
                }
            }
#endif
        }
#if defined(WOOL_PERF)
        WOOL_PERF_LOG("[perf] frame %d: %.1fms total | pump %.1f mid %.1f fx %.1f draw %.1f begin %.1f upload %.1f mesh %.1f pass %.1f present %.1f",
                      frame_no, (wool_now() - iter_t0) * 1e3,
                      pf_pump, pf_mid, pf_fx, pf_draw, pf_begin, pf_upload, pf_mesh, pf_pass, pf_present);
#endif
        if (getenv("WOOL_PROFILE") && frame_no % 30 == 1)
            WOOL_LOG("[prof] frame %d: draw %.1f ms  tris %u  smoke-mass %.1f\n",
                     frame_no, t_draw * 1e3, ed.world_mesh.tri_count,
                     wool_fx_mass(&ed));
    }

#if defined(WOOL_RENDERER_VULKAN)
    if (ed.use_gpu) preview_gpu_destroy(&ed.gpu, &ed.renderer);
#endif
    renderer_destroy(&ed.renderer);
    wool_sidebar_free_sprite();
    fieldDestroyField(ed.field);
    s7_free(ed.s7);
    wmesh_free(&ed.world_mesh);
    wool_fx_clear(&ed);
    wf_free(&ed.world);
    noisevol_free(&ed.noise);
    free(ed.zbuf);
    SDL_DestroyWindow(ed.window);
    SDL_Quit();
    return 0;
}

/* --- headless ------------------------------------------------------------------------ */

static int g_fail_count = 0;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok: " __VA_ARGS__); printf("\n"); } \
    else { ++g_fail_count; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
} while (0)

static inline int wool_headless(uint32_t w, uint32_t h) {
    Wool ed;
    memset(&ed, 0, sizeof ed);
    ed.light.dx = 0.45f; ed.light.dy = -0.30f; ed.light.dz = 0.84f;
    ed.light.ambient = 0.30f;
    ed.light.intensity = 1.0f;
    wool_materials_default(ed.mats);
    WOOL_ERR("[headless] build UI (%ux%u)\n", w, h);
    wool_build_ui(&ed, w, h);
    CHECK(!ed.terrain_on && ed.sc_terrain && ed.sc_terrain->value[CP_COARSE] < 0.5f,
          "terrain disabled by default (flag off, TERRAIN checkbox off)");
    {
        bool all_on = true;
        for (int i = 0; i < 6; ++i)
            if (!ed.sb[i] || ed.sb[i]->value[CP_COARSE] < 0.5f) all_on = false;
        CHECK(all_on, "all sidebar panel toggles default ON (scene/light/blast/sparks/smoke/stats)");
    }
    ed.terrain_on = true;   /* headless renders the full terrain scene */
    if (ed.sc_terrain) {
        ed.sc_terrain->value[CP_COARSE] = 1.0f;
        ed.sc_terrain->value[CP_FINE] = 0.0f;
        ed.sc_terrain->repaint = true;
    }
    effect_defaults(&ed.fx);
    {   /* WOOL_LOAD=<path> renders a saved effect table instead of the defaults */
        const char* env = getenv("WOOL_LOAD");
        if (env && env[0]) { wool_fx_load(&ed, env); WOOL_ERR("[headless] %s -> smoke.scale=%.3f\n", env, ed.fx.smoke.scale); }
    }
    /* WOOL_HEADLESS_FULLFX=1 keeps the full nuke lifetimes (for late-frame
     * captures); the default run clamps them so the expire + smoke-fade
     * checks complete inside the 200-frame budget */
    const bool fullfx = getenv("WOOL_HEADLESS_FULLFX") != nullptr;
    if (!fullfx) {
        ed.fx.light.lifetime = 1.2f;
        ed.fx.blast.lifetime = 0.8f;
        ed.fx.sparks.lifetime = 1.5f;
        ed.fx.smoke.lifetime = 3.0f;
        /* the saved nuke has buoy/diss/exp = 0 (smoke never fades) — restore
         * the panel defaults so the smoke-fade check can complete in-budget */
        ed.fx.smoke.buoyancy = 2.2f;
        ed.fx.smoke.dissipation = 0.35f;
        ed.fx.smoke.expansion = 0.5f;
    }
    /* push ALL rack widgets from fx — otherwise poll_rack writes the s7 slider
     * defaults back into fx every frame (lifetimes included: the effect would
     * never expire in-budget, and saves would not match what the UI shows) */
    wool_fx_push_widgets(&ed);
    wool_env_push_all(&ed);   /* defaults -> envelope widgets */
    snprintf(ed.fx.name, sizeof ed.fx.name, "%s", ed.effect_name);
    wool_noise_load(&ed);
    wool_scene_build(&ed);
    g_sw_wool = &ed;
    wool_viewport_mesh_sw = wool_sw_overlay;

    CHECK(ed.viewport && ed.sc_trig && ed.stats_box && ed.lt_int_curve && ed.sm_emi_curve,
          "init.scm published all handles");
    {
        uint32_t seen[512];
        uint32_t nseen = 0;
        bool dup = false, badmt = false;
        for (uint32_t n = 1; n < ed.field->nodes && !dup; ++n)
            for (uint32_t i = 0; i < ed.field->node[n].entities; ++i) {
                const uint32_t u = ed.field->node[n].at[i].uid;
                if (!u) continue;
                const uint32_t mt = u >> 24;
                if (mt < 1 || mt > 8) badmt = true;
                for (uint32_t k = 0; k < nseen; ++k)
                    if (seen[k] == u) { dup = true; break; }
                if (!dup && nseen < 512) seen[nseen++] = u;
            }
        CHECK(!dup && !badmt, "all %u entity UIDs unique with a valid mt-* byte (dup=%d badmt=%d)",
              nseen, (int)dup, (int)badmt);
    }
    CHECK(ed.world_mesh.tri_count > 1000, "scene extracted: %u tris", ed.world_mesh.tri_count);
    CHECK(ed.world_mesh.vert_count == ed.world_mesh.tri_count * 3, "6 verts per quad (2 tris)");

    /* in-process effect table round-trip */
    {
        wf_mkdir("test-out");
        CHECK(effect_save(&ed.fx, "test-out/headless_fx.scm"), "effect_save wrote test-out/headless_fx.scm");
        Effect b;
        effect_defaults(&b);
        b.smoke.dissipation += 0.123f;
        b.sparks.count += 7;
        CHECK(effect_load(&b, "test-out/headless_fx.scm", ed.s7), "effect_load parsed the saved table");
        CHECK(memcmp(&b, &ed.fx, sizeof(Effect)) == 0, "save->load round-trip is bit-identical");
    }

    /* fixed-seed scene determinism: rebuild and compare bytes */
    {
        WMesh m2;
        wmesh_init(&m2);
        WField f2;
        const int32_t hx = (int32_t)ed.tg.size_x / 2, hy = (int32_t)ed.tg.size_y / 2;
        wf_init(&f2, -hx, -hy, 0, ed.tg.size_x, ed.tg.size_y, 32);
        wfield_scene_terrain(&f2, ed.tg);
        wfield_compute_sdf(&f2);
        wfield_extract_sn_crystal(&f2, &m2);
        const bool same = m2.vert_count == ed.world_mesh.vert_count &&
                          memcmp(m2.v, ed.world_mesh.v,
                                 (size_t)m2.vert_count * sizeof(WVertex)) == 0;
        CHECK(same, "same seed -> byte-identical scene mesh (%u verts)", m2.vert_count);
        wmesh_free(&m2);
        wf_free(&f2);
    }

    /* drive frames imperatively: trigger at frame 10 at the viewport centre */
    const int cx = (int)(ed.viewport->bounds.l + ed.viewport->bounds.r) / 2;
    const int cy = (int)(ed.viewport->bounds.t + ed.viewport->bounds.b) / 2;
    uint64_t mesh_px = 0, fx_px = 0;
    float alpha30 = -1.0f;
    int ppm_peak = 0, ppm_smoke = 0;
    /* frame budget + dump frames are env-tunable for late-effect captures:
     * WOOL_H_FRAMES / WOOL_H_PEAK / WOOL_H_SMOKE (defaults 200 / 30 / 100) */
    const int h_frames = (int)strtol(getenv("WOOL_H_FRAMES") ? getenv("WOOL_H_FRAMES") : "200", nullptr, 10);
    const int h_peak   = (int)strtol(getenv("WOOL_H_PEAK")   ? getenv("WOOL_H_PEAK")   : "30",  nullptr, 10);
    const int h_smoke  = (int)strtol(getenv("WOOL_H_SMOKE")  ? getenv("WOOL_H_SMOKE")  : "100", nullptr, 10);
    for (int frame = 0; frame < h_frames; ++frame) {   /* > smoke lifetime (3s) so the
                                                       effect must expire */
#if defined(WOOL_PERF)
        const double hf0 = wool_now();
#endif
        if (frame == 10) {
            WoolHit hit;
            if (wool_pick_at(&ed, cx, cy, &hit)) wool_trigger(&ed, hit.px, hit.py, hit.pz);
            else wool_trigger(&ed, 0.0f, 0.0f, 6.0f);
            CHECK(ed.play.active, "triggered at frame 10 (origin %.1f %.1f %.1f)",
                  ed.play.ox, ed.play.oy, ed.play.oz);
        }
        /* WOOL_H_MULTI=1: RETRIGGER off + a second explosion at frame 40 — both
         * must play simultaneously (the retrigger-off feature) */
        if (getenv("WOOL_H_MULTI") && frame == 40) {
            if (ed.sc_retrig) { ed.sc_retrig->value[CP_COARSE] = 0.0f; ed.sc_retrig->repaint = true; }
            ed.retrig = false;
            WoolHit hit;
            if (wool_pick_at(&ed, cx - 220, cy + 60, &hit)) wool_trigger(&ed, hit.px, hit.py, hit.pz);
            else wool_trigger(&ed, 10.0f, -8.0f, 6.0f);
        }
        if (getenv("WOOL_H_MULTI") && frame == 60) {
            CHECK(ed.inst_count == 2, "two simultaneous explosions, old one kept (inst_count %u)", ed.inst_count);
            CHECK(ed.inst_count == 2 && ed.inst[0].view.active && ed.inst[1].view.active,
                  "both instances playing at frame 60");
            CHECK(ed.inst_count == 2 && ed.inst[0].smoke_inited && ed.inst[1].smoke_inited &&
                  smoke_mass(&ed.inst[0].smoke) > 0.0 && smoke_mass(&ed.inst[1].smoke) > 0.0,
                  "both smoke tiles alive (masses %.0f / %.0f)",
                  ed.inst_count == 2 ? smoke_mass(&ed.inst[0].smoke) : -1.0,
                  ed.inst_count == 2 ? smoke_mass(&ed.inst[1].smoke) : -1.0);
        }
        wool_poll_rack(&ed);
        wool_sync_readouts(&ed);
#if defined(WOOL_PERF)
        const double hf1 = wool_now();
#endif
        wool_effect_step(&ed, 1.0f / 60.0f);
#if defined(WOOL_PERF)
        const double hf2 = wool_now();
#endif
        if (frame == h_peak && ed.inst_count > 0) alpha30 = ed.inst[0].smoke_alpha;
        field_new_frame(ed.field);
        field_draw_scene(ed.field);
#if defined(WOOL_PERF)
        {
            const double hf3 = wool_now();
            if (frame < 12 || frame % 20 == 0)
                WOOL_PERF_LOG("[perf] hframe %d: %.2fms | poll %.2f fx %.2f draw %.2f\n",
                             frame, (hf3 - hf0) * 1e3, (hf1 - hf0) * 1e3, (hf2 - hf1) * 1e3, (hf3 - hf2) * 1e3);
        }
#endif
        if (frame == h_peak || frame == h_smoke) {
            Frame out;
            field_frame_init(&out, w, h);
            field_composite(ed.field, &out, 0, 0);
            uint64_t cnt = 0;
            const uint32_t bg = vp_col_background;
            for (uint32_t i = 0; i < out.width * out.height; ++i) {
                if (out.data[i] != bg && (out.data[i] & 0xFF) == 0xFF) ++cnt;
            }
            if (frame == h_peak) { mesh_px = cnt; ppm_peak = wool_write_ppm(&out, "wool_headless.ppm"); }
            else { fx_px = cnt; ppm_smoke = wool_write_ppm(&out, "wool_headless_smoke.ppm"); }
            field_frame_flush(&out);
        }
    }
    CHECK(mesh_px > 20000, "scene+effect pixels rendered at the blast peak (%llu)",
          (unsigned long long)mesh_px);
    CHECK(fx_px > 20000, "scene pixels rendered late in the smoke (%llu)",
          (unsigned long long)fx_px);
    CHECK(ppm_peak == 0, "wrote wool_headless.ppm");
    CHECK(ppm_smoke == 0, "wrote wool_headless_smoke.ppm");
    const bool sm0 = ed.inst_count > 0 && ed.inst[0].smoke_inited;
    CHECK(sm0 && smoke_mass(&ed.inst[0].smoke) >= 0.0, "smoke tile ran (mass %.1f)",
          sm0 ? smoke_mass(&ed.inst[0].smoke) : -1.0);
    if (!fullfx) {
        CHECK(!ed.play.active, "effect expired after its lifetime");
        CHECK(!sm0 || ed.inst[0].smoke_alpha <= 0.001f, "envelope alpha fades to 0.0 at the lifetime end (%.4f)",
              sm0 ? ed.inst[0].smoke_alpha : -1.0f);

        /* smoke fade-out: after the effect ends the tile keeps dissipating
         * (boosted) until its mass drops below the fade threshold — no cut */
        {
            const double m0 = sm0 ? smoke_mass(&ed.inst[0].smoke) : 0.0;
            int guard = 0;
            while (wool_fx_any_alive(&ed) && guard++ < 2400) wool_effect_step(&ed, 1.0f / 60.0f);
            const double m1 = sm0 ? smoke_mass(&ed.inst[0].smoke) : 0.0;
            CHECK(!wool_fx_any_alive(&ed) && m1 <= WOOL_SMOKE_FADE_MASS,
                  "smoke fades out after the effect ends (mass %.1f -> %.2f in %d steps, no cut)",
                  m0, m1, guard);
        }
    }
    CHECK(alpha30 > 0.3f, "envelope alpha > 0 while the smoke plays (%.3f)", alpha30);

    /* terrain toggle end-to-end: off -> empty scene, back on -> restored */
    {
        const bool t0 = ed.terrain_on;
        ed.terrain_on = false;
        wool_scene_build(&ed);
        CHECK(ed.world_mesh.tri_count == 0,
              "terrain OFF -> empty scene mesh (%u tris)", ed.world_mesh.tri_count);
        ed.terrain_on = t0;
        wool_scene_build(&ed);
        CHECK(ed.world_mesh.tri_count > 1000,
              "terrain back ON -> scene restored (%u tris)", ed.world_mesh.tri_count);
    }

    /* --- v2 golden captures ---------------------------------------------------
     * Three new headless PPMs, re-baselined by this change, each with
     * field-level evidence pinned by CHECKs (not just pixels):
     *   wool_headless_crater.ppm    — smoke pooling in a dug crater
     *   wool_headless_split.ppm     — smoke splitting around the crystal prop
     *   wool_headless_mushroom.ppm  — mushroom cloud, vortex-ring cap + stem
     * ----------------------------------------------------------------------- */
    {
        /* helper: run N frames (1/60 each; the sim accumulates to 30 Hz inside
         * wool_effect_step), capture the composited frame at cap_frame */
        #define RUN_CAPTURE(frames, cap_frame, ppm) do { \
            int cap_done = 0; \
            for (int fr = 0; fr < (frames); ++fr) { \
                wool_effect_step(&ed, 1.0f / 60.0f); \
                field_new_frame(ed.field); \
                field_draw_scene(ed.field); \
                if (fr == (cap_frame) && !cap_done) { \
                    cap_done = 1; \
                    Frame out; \
                    field_frame_init(&out, w, h); \
                    field_composite(ed.field, &out, 0, 0); \
                    CHECK(wool_write_ppm(&out, ppm) == 0, "wrote %s", ppm); \
                    field_frame_flush(&out); \
                } \
            } \
        } while (0)

        const uint32_t gn = ed.fx.smoke.grid;
        /* --- (1) crater pooling: dig a bowl into the terrain, trigger inside - */
        {
            ed.terrain_on = true;
            wool_scene_build(&ed);
            const float hh = wf_terrain_h(ed.tg.seed, 0.5f, 0.5f, ed.tg.feature, ed.tg.max_height);
            wf_brush_sphere_occ(&ed.world, 0.5f, 0.5f, hh - 1.0f, 7.0f, 1, WF_SUBTRACT);
            wfield_compute_sdf(&ed.world);
            wmesh_free(&ed.world_mesh);
            wfield_extract_sn_crystal(&ed.world, &ed.world_mesh);
            ++ed.scene_rev; ++wool_viewport_scene_rev;
            ed.fx.smoke.mode = WOOL_SMOKE_BURST;
            ed.fx.smoke.obstacles = 1;
            wool_trigger(&ed, 0.5f, 0.5f, hh - 4.0f);
            RUN_CAPTURE(150, 130, "wool_headless_crater.ppm");
            /* evidence: more smoke mass BELOW the rim than above it */
            {
                const SmokeTile* s = &ed.smoke;
                double below = 0.0, above = 0.0;
                for (uint32_t k = 0; k < s->n; ++k) {
                    const float wz = s->bmin[2] + ((float)k + 0.5f) * s->cell;
                    for (uint32_t j = 0; j < s->n; ++j)
                        for (uint32_t i = 0; i < s->n; ++i) {
                            const double d = s->density[smoke_idx(s, i, j, k)];
                            if (wz < hh + 1.0f) below += d; else above += d;
                        }
                }
                CHECK(below > above && above >= 0.0,
                      "crater capture: smoke pools in the bowl (below-rim mass %.1f > above-rim %.1f)",
                      below, above);
            }
        }
        /* --- (2) split around the crystal prop -------------------------------- */
        {
            ed.terrain_on = true;
            wool_scene_build(&ed);
            char exedir[1024], prop[1200];
            wool_exe_dir(exedir, sizeof exedir);
            snprintf(prop, sizeof prop, "%sassets/prop/crystal.manifold", exedir);
            const float ph = wf_terrain_h(ed.tg.seed, -10.5f, -10.5f, ed.tg.feature, ed.tg.max_height);
            bool loaded = wfield_prop_load(&ed.world, prop, -10, -10, (int32_t)floorf(ph) - 2, 3);
            if (!loaded) {
                /* asset missing (fresh checkout without make_prop): stand-in
                 * solid block in the same place — deterministic */
                wf_brush_box_occ(&ed.world, 0.0f, 0.0f, ph + 4.0f, 6.0f, 6.0f, 6.0f, 0.0f, 3, WF_UNION);
                WOOL_LOG("[headless] crystal.manifold missing — used box stand-in for the split capture\n");
            }
            wfield_compute_sdf(&ed.world);
            wmesh_free(&ed.world_mesh);
            wfield_extract_sn_crystal(&ed.world, &ed.world_mesh);
            ++ed.scene_rev; ++wool_viewport_scene_rev;
            ed.fx.smoke.mode = WOOL_SMOKE_BURST;
            ed.fx.smoke.obstacles = 1;
            ed.fx.smoke.dissipation = 0.05f;   /* keep smoke alive long enough to flow around */
            ed.fx.smoke.lifetime = 4.0f;
            ed.fx.smoke.expansion = 1.5f;   /* widen the tile so the wrap around the 20-wide prop is visible */
            if (ed.smoke_inited) { smoke_free(&ed.smoke); ed.smoke_inited = false; }  /* force re-init with the wider AABB */
            const float th = wf_terrain_h(ed.tg.seed, -14.5f, 0.5f, ed.tg.feature, ed.tg.max_height);
            const float proptop = floorf(ph) - 2.0f + 16.0f; (void)proptop;
            wool_trigger(&ed, -14.0f, 0.5f, th + 2.0f);   /* west of the prop face */   /* at the prop west face: the burst engulfs it and splits around */
            RUN_CAPTURE(300, 280, "wool_headless_split.ppm");
            {
                const SmokeTile* s = &ed.smoke;
                /* wall slab = the 4 world units in front of the prop's west face
                 * (x=-10): the burst piles there and free-slip slides it ±y */
                double nfl = 0.0, sfl = 0.0, inside = 0.0, west = 0.0;
                for (uint32_t k = 0; k < s->n; ++k)
                    for (uint32_t j = 0; j < s->n; ++j)
                        for (uint32_t i = 0; i < s->n; ++i) {
                            const uint32_t c = smoke_idx(s, i, j, k);
                            const float wx = s->bmin[0] + ((float)i + 0.5f) * s->cell;
                            const float wy = s->bmin[1] + ((float)j + 0.5f) * s->cell;
                            const double d = s->density[c];
                            if (s->solid[c]) inside += d;
                            else if (wx < -14.0f) west += d;
                            else if (wx <= -9.0f) {
                                if (wy > 4.0f) nfl += d;
                                else if (wy < -4.0f) sfl += d;
                            }
                        }
                CHECK(inside == 0.0, "split capture: zero density inside the prop (bitwise)");
                CHECK(west > 1.0 && nfl > 0.05 && sfl > 0.05,
                      "split capture: smoke piles at the prop face AND slides to both flanks (west %.1f, N %.2f, S %.2f)",
                      west, nfl, sfl);
                ed.fx.smoke.dissipation = 0.35f;
                ed.fx.smoke.lifetime = 3.0f;
                ed.fx.smoke.expansion = 0.5f;
            }
        }
        /* --- (3) mushroom: vortex-ring cap over a stem ------------------------ */
        {
            ed.terrain_on = true;
            wool_scene_build(&ed);
            ed.fx.smoke.mode = WOOL_SMOKE_MUSHROOM;
            ed.fx.smoke.obstacles = 1;
            ed.fx.smoke.has_hot = 1;   /* hot core tint for the capture */
            const float hh = wf_terrain_h(ed.tg.seed, 0.5f, 0.5f, ed.tg.feature, ed.tg.max_height);
            wool_trigger(&ed, 0.5f, 0.5f, hh);
            RUN_CAPTURE(170, 150, "wool_headless_mushroom.ppm");
            {
                const SmokeTile* s = &ed.smoke;
                /* cap slice = the z slice with the most mass above the stem */
                double best = -1.0;
                uint32_t capk = 0;
                for (uint32_t k = 0; k < s->n; ++k) {
                    double sz = 0.0;
                    for (uint32_t j = 0; j < s->n; ++j)
                        for (uint32_t i = 0; i < s->n; ++i)
                            sz += s->density[smoke_idx(s, i, j, k)];
                    if (sz > best) { best = sz; capk = k; }
                }
                /* radial profile in the cap slice around its centroid */
                double mx = 0, my = 0, mt = 0;
                for (uint32_t j = 0; j < s->n; ++j)
                    for (uint32_t i = 0; i < s->n; ++i) {
                        const double d = s->density[smoke_idx(s, i, j, capk)];
                        mx += d * (double)i; my += d * (double)j; mt += d;
                    }
                if (mt > 0) { mx /= mt; my /= mt; }
                double ring = 0.0, core = 0.0;
                for (uint32_t j = 0; j < s->n; ++j)
                    for (uint32_t i = 0; i < s->n; ++i) {
                        const double d = s->density[smoke_idx(s, i, j, capk)];
                        const double r = sqrt(((double)i - mx) * ((double)i - mx) +
                                              ((double)j - my) * ((double)j - my));
                        if (r >= 2.0 && r <= 7.0) ring += d;
                        else if (r < 2.0) core += d;
                    }
                WOOL_LOG("[headless] mushroom cap slice k=%u mass %.1f: ring %.1f core %.1f\n",
                         capk, best, ring, core);
                CHECK(mt > 0.0 && ring > core,
                      "mushroom capture: vortex-ring cap reads (ring mass %.1f > core %.1f at cap slice %u)",
                      ring, core, capk);
            }
            /* resolution honesty: same check at 96^3 (the ring must read there
             * too; the [perf] cost at 96^3 is reported in the WOOL_SIM_GPU
             * section — it exceeds the 3 ms step budget, so 64^3 stays the
             * documented default for mushroom mode) */
            {
                ed.fx.smoke.grid = 96;
                if (ed.smoke_inited) { smoke_free(&ed.smoke); ed.smoke_inited = false; }
                ed.fx.smoke.mode = WOOL_SMOKE_MUSHROOM;
                ed.fx.smoke.obstacles = 1;
                const float hh = wf_terrain_h(ed.tg.seed, 0.5f, 0.5f, ed.tg.feature, ed.tg.max_height);
                wool_trigger(&ed, 0.5f, 0.5f, hh);
                for (int fr = 0; fr < 170; ++fr) wool_effect_step(&ed, 1.0f / 60.0f);
                const SmokeTile* s = &ed.smoke;
                CHECK(s->n == 96, "mushroom 96^3 tile allocated (n=%u)", s->n);
                double best = -1.0; uint32_t capk = 0;
                for (uint32_t k = 0; k < s->n; ++k) {
                    double sz = 0.0;
                    for (uint32_t j = 0; j < s->n; ++j)
                        for (uint32_t i = 0; i < s->n; ++i)
                            sz += s->density[smoke_idx(s, i, j, k)];
                    if (sz > best) { best = sz; capk = k; }
                }
                double mx = 0, my = 0, mt = 0;
                for (uint32_t j = 0; j < s->n; ++j)
                    for (uint32_t i = 0; i < s->n; ++i) {
                        const double d = s->density[smoke_idx(s, i, j, capk)];
                        mx += d * (double)i; my += d * (double)j; mt += d;
                    }
                if (mt > 0) { mx /= mt; my /= mt; }
                double ring = 0.0, core = 0.0;
                for (uint32_t j = 0; j < s->n; ++j)
                    for (uint32_t i = 0; i < s->n; ++i) {
                        const double d = s->density[smoke_idx(s, i, j, capk)];
                        const double r = sqrt(((double)i - mx) * ((double)i - mx) +
                                              ((double)j - my) * ((double)j - my));
                        if (r >= 3.0 && r <= 10.0) ring += d;
                        else if (r < 3.0) core += d;
                    }
                WOOL_LOG("[headless] mushroom 96^3 cap slice k=%u: ring %.1f core %.1f\n",
                         capk, ring, core);
                CHECK(mt > 0.0 && ring > core,
                      "mushroom 96^3: vortex-ring cap reads too (ring %.1f > core %.1f at cap slice %u) — 64^3 stays the default (96^3 GPU step is over budget)",
                      ring, core, capk);
                ed.fx.smoke.grid = 64;
                if (ed.smoke_inited) { smoke_free(&ed.smoke); ed.smoke_inited = false; }
            }
            ed.fx.smoke.has_hot = 0;
            ed.fx.smoke.mode = WOOL_SMOKE_BURST;
        }
        (void)gn;
        #undef RUN_CAPTURE
    }

#if defined(WOOL_RENDERER_VULKAN)
    /* --- v2 GPU<->CPU parity + GPU [perf] (WOOL_SIM_GPU=1) ---------------------
     * Runs the FULL NS step (forces, advect, project, commit) K times on a
     * headless Vulkan compute device and the identical K steps on the CPU,
     * then compares u/v/w/density/temp BITWISE (the parity contract; a stated
     * tolerance is the fallback only if bitwise proves impossible — report
     * max-abs-diff either way). Also logs [perf] smoke_gpu_* phase times and
     * CPU smoke_step timings at 64^3/96^3 x iterations 20/30/40/60 for
     * docs/perf-v2.md. Skipped unless WOOL_SIM_GPU=1 (needs a Vulkan device). */
    if (getenv("WOOL_SIM_GPU")) {
        NsGpu g;
        const bool gpu_ok = nsgpu_init_headless(&g);
        CHECK(gpu_ok, "WOOL_SIM_GPU=1: headless Vulkan compute device created");
        if (gpu_ok) {
            const uint32_t n = 64;
            const float bmin[3] = { -10, -10, 0 }, bmax[3] = { 10, 10, 20 };
            /* world with a floor + pillar (same fixture as wool-tests (c)) */
            WField f;
            wf_init(&f, -16, -16, 0, 32, 32, 24);
            wf_brush_box_occ(&f, 0.0f, 0.0f, 3.0f, 16.0f, 16.0f, 3.0f, 0.0f, 1, WF_UNION);
            wf_brush_box_occ(&f, 0.0f, 0.0f, 12.0f, 3.0f, 3.0f, 4.0f, 0.0f, 3, WF_UNION);
            wfield_compute_sdf(&f);
            Effect e;
            effect_defaults(&e);
            e.smoke.solver = WOOL_SOLVER_NS;
            e.smoke.obstacles = 1;
            e.smoke.mode = WOOL_SMOKE_BURST;
            e.smoke.buoyancy = 2.2f;
            e.smoke.dissipation = 0.05f;
            e.smoke.vorticity = 0.15f;
            e.smoke.perturb = 0.2f;
            e.smoke.iterations = 60;   /* default */
            SmokeTile cpu, gpu_t;
            smoke_init(&cpu, n, bmin, bmax, 1u);
            smoke_init(&gpu_t, n, bmin, bmax, 1u);
            NsParams p;
            const float org[3] = { 0, 0, 8 };
            ns_make_params(&p, &cpu, &e.smoke, org, 1.0f, 1.0f / 30.0f, 0.5f);
            p.emit_on = 1;
            p.emit_radius = 2.0f;
            p.emit_rate = 1.0f;
            p.emit_speed = 6.0f;
            ns_reset(&cpu, &p);
            ns_build_solids(&cpu, &f);
            cpu.solids_rev = 77;
            /* GPU side: alloc (uploads masks + noise), reset, K steps */
            CHECK(nsgpu_alloc(&g, n, &cpu, &ed.noise, true), "nsgpu_alloc(64) with masks+noise");
            CHECK(nsgpu_reset_blocking(&g, &p), "GPU tile reset dispatched");
            if (getenv("WOOL_SIM_GPU_TRACE")) {
                CHECK(nsgpu_download(&g, &gpu_t), "download after reset");
                const NsParams* hp = (const NsParams*)g.map[18];
                WOOL_LOG("[parity] post-reset: host params n=%u tamb_hi=%.3f emit_on=%d | cpu temp[k=0]=%.6f [k=63]=%.6f | gpu temp[k=0]=%.6f [k=63]=%.6f  cpu u[0]=%.6f gpu u[0]=%.6f\n",
                         hp->n, hp->tamb_hi, hp->emit_on,
                         cpu.temp[0], cpu.temp[(size_t)(n - 1) * n * n],
                         gpu_t.temp[0], gpu_t.temp[(size_t)(n - 1) * n * n],
                         cpu.u[0], gpu_t.u[0]);
            }
            const char* kenv = getenv("WOOL_SIM_GPU_STEPS");
            const int K = kenv ? atoi(kenv) : 20;
            const bool trace = getenv("WOOL_SIM_GPU_TRACE") != nullptr;
            const size_t nu = (size_t)(n + 1) * n * n, nv2 = (size_t)n * (n + 1) * n,
                         nw = (size_t)n * n * (n + 1), n3 = (size_t)n * n * n;
            for (int k = 0; k < K; ++k) {
                CHECK(nsgpu_step_blocking(&g, &p), "GPU NS step %d submitted", k);
                ns_step(&cpu, &p, &ed.noise);
                if (trace) {
                    CHECK(nsgpu_download(&g, &gpu_t), "download after step %d", k);
                    double sd = 0.0, gd = 0.0, st_ = 0.0, gt = 0.0;
                    for (size_t i = 0; i < n3; ++i) { sd += cpu.density[i]; gd += gpu_t.density[i];
                                                        st_ += cpu.temp[i]; gt += gpu_t.temp[i]; }
                    WOOL_LOG("[parity] step %2d sums: cpu dens %.4f gpu dens %.4f | cpu temp %.1f gpu temp %.4f | gpu mass_q=%.1f\n",
                             k, sd, gd, st_, gt, nsgpu_mass(&g));
                    struct { const char* name; const float* a; const float* b; size_t cnt; } tc[5] = {
                        { "u", cpu.u, gpu_t.u, nu }, { "v", cpu.v, gpu_t.v, nv2 },
                        { "w", cpu.w, gpu_t.w, nw }, { "density", cpu.density, gpu_t.density, n3 },
                        { "temp", cpu.temp, gpu_t.temp, n3 },
                    };
                    for (int a = 0; a < 5; ++a) {
                        double maxd = 0.0; size_t bad = 0;
                        for (size_t i = 0; i < tc[a].cnt; ++i) {
                            const double d = fabs((double)tc[a].a[i] - (double)tc[a].b[i]);
                            if (d > maxd) maxd = d;
                            if (tc[a].a[i] != tc[a].b[i]) ++bad;
                        }
                        WOOL_LOG("[parity] step %2d %s: max-abs-diff %.3g, %zu/%zu words differ\n",
                                 k, tc[a].name, maxd, bad, tc[a].cnt);
                    }
                }
            }
            WOOL_LOG("[perf] smoke_gpu_emit %.3f ms  forces %.3f  advect %.3f  project %.3f  commit %.3f  step %.3f  (host %.3f, n=64 iters=%u, %d steps, timestamps %s)\n",
                     g.t_emit, g.t_forces, g.t_advect, g.t_project, g.t_commit, g.t_step,
                     g.host_step_ms, p.iterations, K, g.ts_ok ? "on" : "off(host)");
            CHECK(nsgpu_download(&g, &gpu_t), "GPU field buffers downloaded");
            /* Parity contract: the full NS step (forces, advect, project, commit)
             * GPU vs CPU. Both sides are contraction-free (CPU: #pragma STDC
             * FP_CONTRACT OFF in smoke.h; GPU: `precise` on every buffer member
             * + local -> NoContraction decorations in ns.comp), Jacobi reads
             * only the previous buffer (parallel-safe), fixed op order mirrored
             * 1:1. BITWISE is the target; across ISAs the residual is driver
             * ulp differences in OpFDiv/OpSqrt (not app-controllable), measured
             * here — so the test is: BITWISE if achievable, else the STATED
             * TOLERANCE max-abs-diff <= 1e-4 over K steps (measured ~4e-6 at
             * K=20 on Intel Arc / Mesa 26.3.2; the projection keeps the diff
             * bounded, it does not amplify chaotically). */
            struct { const char* name; const float* a; const float* b; size_t cnt; } cmp[5] = {
                { "u", cpu.u, gpu_t.u, nu }, { "v", cpu.v, gpu_t.v, nv2 },
                { "w", cpu.w, gpu_t.w, nw }, { "density", cpu.density, gpu_t.density, n3 },
                { "temp", cpu.temp, gpu_t.temp, n3 },
            };
            bool bitwise = true;
            double worst = 0.0;
            for (int a = 0; a < 5; ++a) {
                double maxd = 0.0;
                for (size_t i = 0; i < cmp[a].cnt; ++i) {
                    const double d = fabs((double)cmp[a].a[i] - (double)cmp[a].b[i]);
                    if (d > maxd) maxd = d;
                }
                if (maxd > worst) worst = maxd;
                const bool same = memcmp(cmp[a].a, cmp[a].b, cmp[a].cnt * sizeof(float)) == 0;
                if (!same) bitwise = false;
                WOOL_LOG("[parity] %s: %s (max-abs-diff %.3g over %zu)\n",
                         cmp[a].name, same ? "BITWISE" : "DIFFERS", maxd, cmp[a].cnt);
            }
            if (bitwise)
                WOOL_LOG("[parity] GPU<->CPU: %d fixed NS steps BITWISE over u/v/w/density/temp\n", K);
            else
                WOOL_LOG("[parity] GPU<->CPU: %d steps, stated tolerance 1e-4: worst max-abs-diff %.3g (driver OpFDiv/OpSqrt ulps; NoContraction on both sides)\n",
                         K, worst);
            CHECK(bitwise || worst <= 1e-4,
                  "GPU<->CPU parity over %d fixed NS steps: %s (worst max-abs-diff %.3g <= 1e-4 stated tolerance)",
                  K, bitwise ? "BITWISE" : "within tolerance", worst);
            /* CPU [perf] sweep: 64^3 and 96^3 x iterations 20/30/40/60 */
            {
                const uint32_t ns_list[2] = { 64, 96 };
                const uint32_t it_list[4] = { 20, 30, 40, 60 };
                for (int gi = 0; gi < 2; ++gi) {
                    const uint32_t nn = ns_list[gi];
                    SmokeTile st;
                    const float b2[3] = { -10, -10, 0 }, b3[3] = { 10, 10, 20 };
                    smoke_init(&st, nn, b2, b3, 1u);
                    NsParams sp;
                    ns_make_params(&sp, &st, &e.smoke, org, 1.0f, 1.0f / 30.0f, 0.5f);
                    sp.emit_on = 1; sp.emit_radius = 2.0f; sp.emit_rate = 1.0f;
                    ns_reset(&st, &sp);
                    ns_build_solids(&st, &f);
                    for (int ii = 0; ii < 4; ++ii) {
                        sp.iterations = it_list[ii];
                        ns_reset(&st, &sp);
                        const double t0 = ns_now_ms();
                        const int steps = 10;
                        for (int k = 0; k < steps; ++k) ns_step(&st, &sp, &ed.noise);
                        const double ms = (ns_now_ms() - t0) / steps;
                        WOOL_LOG("[perf] smoke_step_cpu n=%u iters=%u: %.3f ms/step (%.1f us/cell-pass-equiv, 30 Hz budget 3.0 ms)\n",
                                 nn, it_list[ii], ms, ms * 1e3 / ((double)nn * nn * nn) * 1e3);
                        /* GPU at the same setting */
                        if (nn == 64 || nn == 96) {
                            if (!g.ok || g.n != nn) CHECK(nsgpu_alloc(&g, nn, &st, &ed.noise, true), "nsgpu_alloc(%u)", nn);
                            CHECK(nsgpu_reset_blocking(&g, &sp), "GPU reset n=%u", nn);
                            for (int k = 0; k < 10; ++k) nsgpu_step_blocking(&g, &sp);
                            WOOL_LOG("[perf] smoke_gpu_step n=%u iters=%u: %.3f ms/step (emit %.3f forces %.3f advect %.3f project %.3f commit %.3f)\n",
                                     nn, it_list[ii], g.t_step, g.t_emit, g.t_forces,
                                     g.t_advect, g.t_project, g.t_commit);
                        }
                    }
                    smoke_free(&st);
                }
            }
            smoke_free(&cpu);
            smoke_free(&gpu_t);
            wf_free(&f);
            nsgpu_destroy(&g);
        }
    } else {
        WOOL_LOG("[headless] WOOL_SIM_GPU not set — GPU<->CPU parity + GPU [perf] skipped (CPU-only run)\n");
    }
#endif

    WOOL_LOG("[headless] done: %d failures\n", g_fail_count);
    const int rc = g_fail_count > 100 ? 100 : g_fail_count;
    wmesh_free(&ed.world_mesh);
    wool_fx_clear(&ed);
    wf_free(&ed.world);
    noisevol_free(&ed.noise);
    free(ed.zbuf);
    wool_sidebar_free_sprite();
    fieldDestroyField(ed.field);
    s7_free(ed.s7);
    return rc;
}
