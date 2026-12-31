/**
 * @file src/nsgpu.h
 * @brief Wool v2 NS smoke sim on GPU compute — the sanctioned effects-overlay
 * carve-out (never the world path). One compute pipeline (shaders/ns.comp,
 * pass selected by push constant) mirrors the CPU solver in src/smoke.h
 * op-for-op, so the GPU step matches the CPU headless step BITWISE (pinned by
 * the parity test in `wool --headless` with WOOL_SIM_GPU=1 on a machine with
 * a Vulkan device; the FP_CONTRACT-OFF / no-FMA / fixed-op-order contract is
 * documented in both files).
 *
 * Two hosts use this manager:
 *   - preview_gpu.h borrows the renderer's device/queue and records the step
 *     into the frame's command buffer (interactive GPU path);
 *   - wool --headless creates a bare headless device (no surface) and runs
 *     blocking steps for the parity test + [perf] timestamp measurements.
 *
 * Buffers (SSBO, device-local): u,v,w (MAC faces), cell (vec2 density,temp),
 * pa/pb (pressure ping-pong, warm-started across steps), div, frc, uc, uc2,
 * cell2, ev, solid/fsx/fsy/fsz (uint masks), active; plus host-visible params
 * (NsParams, 1:1 std430) and stats (box[6], maxv, mass). The noise volume is
 * a R8_UINT 3D texture sampled with a manual trilinear (same chain as the
 * CPU noisevol_sample) for the perturbation seeding.
 *
 * Cost per step: ~19 + iterations compute dispatches over n^3 (early-out on
 * the active mask); measured with timestamp queries into wool-debug.log
 * [perf] lines smoke_gpu_{emit,forces,advect,project,commit,step} — see
 * docs/perf-v2.md.
 */
#pragma once

#if defined(WOOL_RENDERER_VULKAN)

#include <vulkan/vulkan.h>

#include "smoke.h"

/* pass ids — must match shaders/ns.comp */
enum {
    NS_PASS_RESET_STATS = 0,
    NS_PASS_EMIT = 1,
    NS_PASS_EMIT_SCATTER = 2,
    NS_PASS_MASK = 3,
    NS_PASS_FORCES_A = 4,
    NS_PASS_FORCES_B = 5,
    NS_PASS_ADV_VEL = 6,
    NS_PASS_SCATTER = 7,
    NS_PASS_ADV_SCALAR = 8,
    NS_PASS_DIV = 9,
    NS_PASS_JACOBI = 10,
    NS_PASS_GRAD = 11,
    NS_PASS_COMMIT = 12,
    NS_PASS_INIT_CELL = 13,
    NS_PASS_INIT_FACES = 14,
};

#define NSGPU_NBUF 20   /* bindings 0..19 (19 = noise sampler) */

/** @brief Phase timestamp groups (pairs of query indices). */
enum { NS_TS_EMIT = 0, NS_TS_FORCES = 2, NS_TS_ADVECT = 4, NS_TS_PROJECT = 6,
       NS_TS_COMMIT = 8, NS_TS_STEP = 10, NS_TS_COUNT = 12 };

typedef struct {
    bool     ok;
    bool     own_device;      /* headless creates its own instance+device */
    VkInstance       inst;
    VkPhysicalDevice phys;
    VkDevice         dev;
    VkQueue          queue;
    uint32_t         qfam;
    VkCommandPool    pool;
    VkCommandBuffer  cmd;      /* headless one-shot buffer */
    VkPipelineLayout layout;
    VkPipeline       pipe;
    VkDescriptorSetLayout dsl;
    VkDescriptorPool      dpool;
    VkDescriptorSet       set;
    VkBuffer       buf[NSGPU_NBUF];
    VkDeviceMemory mem[NSGPU_NBUF];
    void*          map[NSGPU_NBUF];     /* non-null for host-visible buffers */
    VkDeviceSize   cap[NSGPU_NBUF];
    VkImage        noise_img;
    VkDeviceMemory noise_mem;
    VkImageView    noise_view;
    VkSampler      noise_sampler;
    VkQueryPool    ts;
    bool           ts_ok;
    float          ts_period;           /* ns per timestamp unit */
    uint32_t       n;
    uint32_t       noise_n;
    /* last completed step's phase times (ms), from timestamp queries */
    double         t_emit, t_forces, t_advect, t_project, t_commit, t_step;
    double         host_step_ms;        /* fallback when timestamps unavailable */
    /* readback staging for the parity test / CPU-mirror */
    VkBuffer       rb;
    VkDeviceMemory rb_mem;
    void*          rb_map;
    VkDeviceSize   rb_cap;
    /* Per-frame-slot stats readback (interactive path). The compute writes the
     * single stats SSBO buf[17] on every step, but with 2 frames in flight the
     * previous frame's submission may still be writing it when the CPU reads
     * after begin_frame's fence wait (that fence only guarantees the frame from
     * 2 slots ago) -> torn/zero mass -> smoke_alive flapped -> smoke blink under
     * input jitter. The frame cmd buffer therefore copies buf[17] into
     * stats_rb[slot] (nsgpu_record_stats_copy) and the CPU reads only the slot
     * whose fence was just waited on (nsgpu_mass_slot). Slot count = 2, matching
     * the backend's VK_MAX_FRAMES_IN_FLIGHT. */
    VkBuffer       stats_rb;
    VkDeviceMemory stats_rb_mem;
    void*          stats_rb_map;
    bool           stats_rb_valid[2];
} NsGpu;

static inline bool nsgpu_stats_rb_alloc(NsGpu* restrict g);

static inline uint32_t nsgpu_find_mem(VkPhysicalDevice phys, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
            return i;
    return UINT32_MAX;
}

static inline bool nsgpu_buffer(NsGpu* restrict g, int b, VkDeviceSize size,
                                VkBufferUsageFlags usage, VkMemoryPropertyFlags props) {
    if (g->mem[b]) {
        if (g->map[b]) vkUnmapMemory(g->dev, g->mem[b]);
        vkDestroyBuffer(g->dev, g->buf[b], nullptr);
        vkFreeMemory(g->dev, g->mem[b], nullptr);
        g->buf[b] = VK_NULL_HANDLE; g->mem[b] = VK_NULL_HANDLE; g->map[b] = nullptr;
    }
    if (size == 0) size = 16;
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(g->dev, &bi, nullptr, &g->buf[b]) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(g->dev, g->buf[b], &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = nsgpu_find_mem(g->phys, mr.memoryTypeBits, props) };
    if (ai.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(g->dev, &ai, nullptr, &g->mem[b]) != VK_SUCCESS) return false;
    vkBindBufferMemory(g->dev, g->buf[b], g->mem[b], 0);
    if (props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
        if (vkMapMemory(g->dev, g->mem[b], 0, size, 0, &g->map[b]) != VK_SUCCESS) return false;
    g->cap[b] = size;
    return true;
}

/** @brief Create a bare headless Vulkan device (no surface) for the parity
 *         test + GPU [perf] measurements in `wool --headless`. */
static inline bool nsgpu_init_headless(NsGpu* restrict g) {
    memset(g, 0, sizeof *g);
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "wool-headless-ns", .apiVersion = VK_API_VERSION_1_2 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app };
    if (vkCreateInstance(&ici, nullptr, &g->inst) != VK_SUCCESS) return false;
    uint32_t nphys = 0;
    vkEnumeratePhysicalDevices(g->inst, &nphys, nullptr);
    if (!nphys) return false;
    VkPhysicalDevice* phys = (VkPhysicalDevice*)malloc(nphys * sizeof(VkPhysicalDevice));
    vkEnumeratePhysicalDevices(g->inst, &nphys, phys);
    VkPhysicalDevice chosen = VK_NULL_HANDLE;
    uint32_t qfam = UINT32_MAX;
    float ts_period = 0.0f;
    bool ts_ok = false;
    for (uint32_t i = 0; i < nphys; ++i) {
        uint32_t nq = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(phys[i], &nq, nullptr);
        VkQueueFamilyProperties* qp = (VkQueueFamilyProperties*)malloc(nq * sizeof(VkQueueFamilyProperties));
        vkGetPhysicalDeviceQueueFamilyProperties(phys[i], &nq, qp);
        for (uint32_t q = 0; q < nq; ++q)
            if (qp[q].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                chosen = phys[i]; qfam = q;
                ts_ok = qp[q].timestampValidBits != 0;
                break;
            }
        free(qp);
        if (chosen) break;
    }
    free(phys);
    if (!chosen) return false;
    VkPhysicalDeviceProperties pp;
    vkGetPhysicalDeviceProperties(chosen, &pp);
    ts_period = pp.limits.timestampPeriod;   /* ns per timestamp unit */
    g->phys = chosen;
    g->qfam = qfam;
    g->ts_ok = ts_ok;
    g->ts_period = ts_period;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = qfam, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
    if (vkCreateDevice(chosen, &dci, nullptr, &g->dev) != VK_SUCCESS) return false;
    vkGetDeviceQueue(g->dev, qfam, 0, &g->queue);
    VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = qfam, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    if (vkCreateCommandPool(g->dev, &pci, nullptr, &g->pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = g->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    if (vkAllocateCommandBuffers(g->dev, &cai, &g->cmd) != VK_SUCCESS) return false;
    g->own_device = true;
    return true;
}

/** @brief Borrow the renderer's device/queue for the interactive preview. */
static inline bool nsgpu_init_shared(NsGpu* restrict g, RendererContext* restrict ctx) {
    memset(g, 0, sizeof *g);
    g->phys = ctx->physical_device;
    g->dev = ctx->device;
    g->queue = ctx->graphics_queue;
    g->qfam = ctx->graphics_family;
    g->pool = ctx->command_pool;
    g->own_device = false;
    VkQueueFamilyProperties qp;
    vkGetPhysicalDeviceQueueFamilyProperties(g->phys, &g->qfam, &qp);
    g->ts_ok = false;   /* preview path: no per-step timestamp readback (would stall);
                         * GPU [perf] numbers come from the headless device instead */
    VkPhysicalDeviceProperties pp;
    vkGetPhysicalDeviceProperties(g->phys, &pp);
    g->ts_period = pp.limits.timestampPeriod;
    /* one-shot command buffer for mask/noise uploads (alloc/free of buffers
     * happens outside frame recording, so a dedicated buffer is safe) */
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = g->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    if (vkAllocateCommandBuffers(g->dev, &cai, &g->cmd) != VK_SUCCESS) return false;
    return true;
}

/* SPIR-V embedded at build time (CMakeLists.txt compiles ns.comp) */
static const char nsgpu_comp_spv_data[] = {
    #embed "../shaders/ns.comp.spv"
    , 0
};

static inline bool nsgpu_create_pipeline(NsGpu* restrict g) {
    VkDevice dev = g->dev;
    /* descriptor set layout: bindings 0..18 SSBO, 19 combined image sampler */
    VkDescriptorSetLayoutBinding lb[NSGPU_NBUF];
    for (int i = 0; i < 19; ++i) {
        lb[i] = (VkDescriptorSetLayoutBinding){ .binding = (uint32_t)i,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT };
    }
    lb[19] = (VkDescriptorSetLayoutBinding){ .binding = 19,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT };
    VkDescriptorSetLayoutCreateInfo dlci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = NSGPU_NBUF, .pBindings = lb };
    if (vkCreateDescriptorSetLayout(dev, &dlci, nullptr, &g->dsl) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &g->dsl,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &(VkPushConstantRange){ .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .offset = 0, .size = 32 } };
    if (vkCreatePipelineLayout(dev, &plci, nullptr, &g->layout) != VK_SUCCESS) return false;
    VkShaderModule mod;
    VkShaderModuleCreateInfo smci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(nsgpu_comp_spv_data), .pCode = (const uint32_t*)nsgpu_comp_spv_data };
    if (vkCreateShaderModule(dev, &smci, nullptr, &mod) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = mod, .pName = "main" },
        .layout = g->layout };
    VkResult r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpci, nullptr, &g->pipe);
    vkDestroyShaderModule(dev, mod, nullptr);
    if (r != VK_SUCCESS) return false;
    VkDescriptorPoolSize ps[2] = {
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 19 },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 },
    };
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps };
    if (vkCreateDescriptorPool(dev, &dpci, nullptr, &g->dpool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = g->dpool, .descriptorSetCount = 1, .pSetLayouts = &g->dsl };
    if (vkAllocateDescriptorSets(dev, &dsai, &g->set) != VK_SUCCESS) return false;
    if (g->ts_ok) {
        VkQueryPoolCreateInfo qpci = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = NS_TS_COUNT };
        if (vkCreateQueryPool(dev, &qpci, nullptr, &g->ts) != VK_SUCCESS) g->ts_ok = false;
    }
    return true;
}

/** @brief (Re)upload the solid/fsx/fsy/fsz masks from a CPU tile into the
 *         existing mask SSBOs (same grid n — called when the scene/terrain
 *         changed and ns_build_solids rebuilt the mask). One-shot submits. */
static inline bool nsgpu_upload_masks(NsGpu* restrict g, const SmokeTile* restrict proto) {
    const uint32_t n = g->n;
    const VkDeviceSize su = (VkDeviceSize)(n + 1) * n * n * 4;
    const VkDeviceSize sv = (VkDeviceSize)n * (n + 1) * n * 4;
    const VkDeviceSize sw = (VkDeviceSize)n * n * (n + 1) * 4;
    const VkDeviceSize sm = (VkDeviceSize)n * n * n * 4;
    VkDeviceSize need = su > sv ? su : sv;
    need = need > sw ? need : sw;
    need = need > sm ? need : sm;
    VkBuffer stage; VkDeviceMemory stm;
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = need, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT };
    if (vkCreateBuffer(g->dev, &bi, nullptr, &stage) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(g->dev, stage, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = nsgpu_find_mem(g->phys, mr.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g->dev, &ai, nullptr, &stm) != VK_SUCCESS)
        return false;
    vkBindBufferMemory(g->dev, stage, stm, 0);
    void* m;
    if (vkMapMemory(g->dev, stm, 0, need, 0, &m) != VK_SUCCESS) return false;
    uint8_t* bytes[4] = { proto->solid, proto->fsx, proto->fsy, proto->fsz };
    VkDeviceSize sz[4] = { sm, su, sv, sw };
    int dst[4] = { 12, 13, 14, 15 };
    for (int i = 0; i < 4; ++i) {
        uint32_t* d = (uint32_t*)m;
        for (size_t j = 0; j < sz[i] / 4; ++j) d[j] = bytes[i][j] ? 1u : 0u;
        vkBeginCommandBuffer(g->cmd, &(VkCommandBufferBeginInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT });
        VkBufferCopy rg = { 0, 0, sz[i] };
        vkCmdCopyBuffer(g->cmd, stage, g->buf[dst[i]], 1, &rg);
        vkEndCommandBuffer(g->cmd);
        vkQueueSubmit(g->queue, 1, &(VkSubmitInfo){ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1, .pCommandBuffers = &g->cmd }, VK_NULL_HANDLE);
        vkQueueWaitIdle(g->queue);
    }
    vkUnmapMemory(g->dev, stm);
    vkDestroyBuffer(g->dev, stage, nullptr);
    vkFreeMemory(g->dev, stm, nullptr);
    return true;
}

/** @brief (Re)allocate all field buffers for grid n and upload the static
 *         masks (solid/fsx/fsy/fsz) + the noise volume texture from the CPU
 *         tile/volume (they only change on scene/grid change). force=1
 *         rebuilds even when n is unchanged (e.g. after a solids rebuild). */
static inline bool nsgpu_alloc(NsGpu* restrict g, uint32_t n, const SmokeTile* restrict proto,
                               const NoiseVol* restrict nv, bool force) {
    if (!g->ok && !nsgpu_create_pipeline(g)) return false;
    g->ok = true;
    if (g->n == n && g->buf[0] && !force) return true;   /* already sized */
    const VkDevice dev = g->dev;
    const size_t n3 = (size_t)n * n * n;
    const VkDeviceSize su = (VkDeviceSize)(n + 1) * n * n * 4;
    const VkDeviceSize sv = (VkDeviceSize)n * (n + 1) * n * 4;
    const VkDeviceSize sw = (VkDeviceSize)n * n * (n + 1) * 4;
    const VkDeviceSize sc = (VkDeviceSize)n3 * 8;          /* vec2 cell / cell2 */
    const VkDeviceSize sf = (VkDeviceSize)n3 * 4;
    const VkDeviceSize s3 = (VkDeviceSize)n3 * 12;         /* frc/uc/uc2/ev */
    const VkDeviceSize sm = (VkDeviceSize)n3 * 4;          /* uint masks */
    const VkBufferUsageFlags ssbo = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bool ok = true;
    ok &= nsgpu_buffer(g, 0, su, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 1, sv, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 2, sw, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 3, sc, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 4, sf, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 5, sf, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 6, sf, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 7, s3, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 8, s3, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 9, s3, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 10, sc, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 11, s3, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 12, sm, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 13, su, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 14, sv, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 15, sw, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 16, sm, ssbo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok &= nsgpu_buffer(g, 17, 48, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    ok &= nsgpu_stats_rb_alloc(g);
    ok &= nsgpu_buffer(g, 18, sizeof(NsParams), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (!ok) return false;
    g->n = n;
    /* upload the masks from the CPU proto tile (one n^3-sample pass on the CPU side) */
    if (!nsgpu_upload_masks(g, proto)) return false;
    /* noise texture (R8_UINT 3D) */
    if (nv && nv->n) {
        if (g->noise_img) { vkDestroySampler(dev, g->noise_sampler, nullptr);
            vkDestroyImageView(dev, g->noise_view, nullptr);
            vkDestroyImage(dev, g->noise_img, nullptr); vkFreeMemory(dev, g->noise_mem, nullptr);
            g->noise_img = VK_NULL_HANDLE; }
        VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_3D, .format = VK_FORMAT_R8_UINT,
            .extent = { nv->n, nv->n, nv->n }, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
        if (vkCreateImage(dev, &ii, nullptr, &g->noise_img) != VK_SUCCESS) return false;
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(dev, g->noise_img, &mr);
        VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = nsgpu_find_mem(g->phys, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(dev, &ai, nullptr, &g->noise_mem) != VK_SUCCESS)
            return false;
        vkBindImageMemory(dev, g->noise_img, g->noise_mem, 0);
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = g->noise_img, .viewType = VK_IMAGE_VIEW_TYPE_3D, .format = VK_FORMAT_R8_UINT,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        if (vkCreateImageView(dev, &vi, nullptr, &g->noise_view) != VK_SUCCESS) return false;
        VkSamplerCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
        if (vkCreateSampler(dev, &si, nullptr, &g->noise_sampler) != VK_SUCCESS) return false;
        /* upload the volume bytes */
        VkBuffer stage = VK_NULL_HANDLE; VkDeviceMemory stm = VK_NULL_HANDLE;
        VkDeviceSize need = (VkDeviceSize)nv->n * nv->n * nv->n;
        VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = need, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT };
        if (vkCreateBuffer(dev, &bi, nullptr, &stage) == VK_SUCCESS) {
            VkMemoryRequirements mr2;
            vkGetBufferMemoryRequirements(dev, stage, &mr2);
            VkMemoryAllocateInfo ai2 = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .allocationSize = mr2.size,
                .memoryTypeIndex = nsgpu_find_mem(g->phys, mr2.memoryTypeBits,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
            if (ai2.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(dev, &ai2, nullptr, &stm) == VK_SUCCESS) {
                vkBindBufferMemory(dev, stage, stm, 0);
                void* m;
                if (vkMapMemory(dev, stm, 0, need, 0, &m) == VK_SUCCESS) {
                    memcpy(m, nv->v, need);
                    vkUnmapMemory(dev, stm);
                    vkBeginCommandBuffer(g->cmd, &(VkCommandBufferBeginInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT });
                    VkImageMemoryBarrier bar = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                        .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                        .image = g->noise_img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                    vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                         0, 0, nullptr, 0, nullptr, 1, &bar);
                    VkBufferImageCopy rg = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 },
                                             { nv->n, nv->n, nv->n } };
                    vkCmdCopyBufferToImage(g->cmd, stage, g->noise_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
                    bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                    bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                         0, 0, nullptr, 0, nullptr, 1, &bar);
                    vkEndCommandBuffer(g->cmd);
                    vkQueueSubmit(g->queue, 1, &(VkSubmitInfo){ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                        .commandBufferCount = 1, .pCommandBuffers = &g->cmd }, VK_NULL_HANDLE);
                    vkQueueWaitIdle(g->queue);
                }
            }
        }
        if (stage) vkDestroyBuffer(dev, stage, nullptr);
        if (stm) vkFreeMemory(dev, stm, nullptr);
        g->noise_n = nv->n;
    }
    /* write the descriptor set */
    {
        VkWriteDescriptorSet ws[NSGPU_NBUF];
        VkDescriptorBufferInfo bi[19];
        for (int i = 0; i < 19; ++i) {
            bi[i] = (VkDescriptorBufferInfo){ g->buf[i], 0, VK_WHOLE_SIZE };
            ws[i] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = g->set, .dstBinding = (uint32_t)i, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[i] };
        }
        VkDescriptorImageInfo ii = { g->noise_sampler, g->noise_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        ws[19] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = g->set, .dstBinding = 19, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii };
        vkUpdateDescriptorSets(dev, NSGPU_NBUF, ws, 0, nullptr);
    }
    return true;
}

static inline void ns_bar(VkCommandBuffer cmd) {
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &(VkMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                             .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                             .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT },
                         0, nullptr, 0, nullptr);
}

/* MUST match the push_constant block in shaders/ns.comp member-for-member:
 * uint pass; uint n; float dt; float cell; float inv_cell; uint axis; uint psrc; uint iters; */
typedef struct { uint32_t pass, n; float dt, cell, inv_cell; uint32_t axis, psrc, iters; } NsPC;

static inline void ns_dispatch(NsGpu* restrict g, VkCommandBuffer cmd, uint32_t pass,
                               uint32_t axis, uint32_t psrc, const NsParams* restrict p) {
    NsPC pc = { pass, g->n, p->dt, p->cell, p->inv_cell, axis, psrc, p->iterations };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->layout, 0, 1, &g->set, 0, nullptr);
    vkCmdPushConstants(cmd, g->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    const uint32_t n = g->n;
    if (pass == NS_PASS_EMIT_SCATTER || pass == NS_PASS_SCATTER || pass == NS_PASS_GRAD || pass == NS_PASS_INIT_FACES) {
        uint32_t dx = (n + 8) / 8, dy = (n + 8) / 8, dz = (n + 8) / 8;
        if (axis == 0) dx = (n + 1 + 8) / 8;
        else if (axis == 1) dy = (n + 1 + 8) / 8;
        else dz = (n + 1 + 8) / 8;
        vkCmdDispatch(cmd, dx, dy, dz);
    } else {
        vkCmdDispatch(cmd, (n + 7) / 8, (n + 7) / 8, (n + 7) / 8);
    }
    ns_bar(cmd);
}

static inline void ns_ts(NsGpu* restrict g, VkCommandBuffer cmd, uint32_t idx) {
    if (g->ts_ok) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, g->ts, idx);
}

/** @brief Record one full NS step (emit + mask + forces + advect + project +
 *         commit) into cmd. The params buffer is updated from p first
 *         (host-visible coherent). Timestamp queries bracket the phases. */
static inline void nsgpu_record_step(NsGpu* restrict g, VkCommandBuffer cmd,
                                     const NsParams* restrict p) {
    memcpy(g->map[18], p, sizeof(NsParams));
    const uint32_t iters = p->iterations ? p->iterations : 30;
    ns_ts(g, cmd, NS_TS_STEP + 0);
    ns_dispatch(g, cmd, NS_PASS_RESET_STATS, 0, 0, p);
    if (p->emit_on) {
        ns_ts(g, cmd, NS_TS_EMIT + 0);
        ns_dispatch(g, cmd, NS_PASS_EMIT, 0, 0, p);
        for (uint32_t a = 0; a < 3; ++a) ns_dispatch(g, cmd, NS_PASS_EMIT_SCATTER, a, 0, p);
        ns_ts(g, cmd, NS_TS_EMIT + 1);
    }
    ns_dispatch(g, cmd, NS_PASS_MASK, 0, 0, p);
    ns_ts(g, cmd, NS_TS_FORCES + 0);
    ns_dispatch(g, cmd, NS_PASS_FORCES_A, 0, 0, p);
    ns_dispatch(g, cmd, NS_PASS_FORCES_B, 0, 0, p);
    ns_ts(g, cmd, NS_TS_FORCES + 1);
    ns_ts(g, cmd, NS_TS_ADVECT + 0);
    ns_dispatch(g, cmd, NS_PASS_ADV_VEL, 0, 0, p);
    for (uint32_t a = 0; a < 3; ++a) ns_dispatch(g, cmd, NS_PASS_SCATTER, a, 0, p);
    ns_dispatch(g, cmd, NS_PASS_ADV_SCALAR, 0, 0, p);
    ns_ts(g, cmd, NS_TS_ADVECT + 1);
    ns_ts(g, cmd, NS_TS_PROJECT + 0);
    ns_dispatch(g, cmd, NS_PASS_DIV, 0, 0, p);
    for (uint32_t it = 0; it < iters; ++it)
        ns_dispatch(g, cmd, NS_PASS_JACOBI, 0, it % 2, p);
    const uint32_t psrc_final = (iters % 2 == 0) ? 0 : 1;
    for (uint32_t a = 0; a < 3; ++a) ns_dispatch(g, cmd, NS_PASS_GRAD, a, psrc_final, p);
    ns_ts(g, cmd, NS_TS_PROJECT + 1);
    ns_ts(g, cmd, NS_TS_COMMIT + 0);
    ns_dispatch(g, cmd, NS_PASS_COMMIT, 0, 0, p);
    ns_ts(g, cmd, NS_TS_COMMIT + 1);
    ns_ts(g, cmd, NS_TS_STEP + 1);
}

/** @brief Record a tile reset (mirror of ns_reset) into cmd. */
static inline void nsgpu_record_reset(NsGpu* restrict g, VkCommandBuffer cmd,
                                      const NsParams* restrict p) {
    memcpy(g->map[18], p, sizeof(NsParams));
    ns_dispatch(g, cmd, NS_PASS_RESET_STATS, 0, 0, p);
    ns_dispatch(g, cmd, NS_PASS_INIT_CELL, 0, 0, p);
    for (uint32_t a = 0; a < 3; ++a) ns_dispatch(g, cmd, NS_PASS_INIT_FACES, a, 0, p);
}

/** @brief One blocking step (headless parity/perf path): begin, record, submit,
 *         wait, then read the timestamp queries into g->t_*. */
static inline bool nsgpu_step_blocking(NsGpu* restrict g, const NsParams* restrict p) {
    const double t0 = ns_now_ms();
    vkBeginCommandBuffer(g->cmd, &(VkCommandBufferBeginInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT });
    if (g->ts_ok) vkCmdResetQueryPool(g->cmd, g->ts, 0, NS_TS_COUNT);
    nsgpu_record_step(g, g->cmd, p);
    vkEndCommandBuffer(g->cmd);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1, .pCommandBuffers = &g->cmd };
    if (vkQueueSubmit(g->queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) return false;
    vkQueueWaitIdle(g->queue);
    g->host_step_ms = ns_now_ms() - t0;
    if (g->ts_ok) {
        uint64_t ts[NS_TS_COUNT];
        if (vkGetQueryPoolResults(g->dev, g->ts, 0, NS_TS_COUNT, sizeof ts, ts,
                                  sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            const double ns = (double)g->ts_period;
            #define NS_MS(a, b) (((double)(ts[b] - ts[a]) * ns) * 1e-6)
            g->t_emit    = NS_MS(NS_TS_EMIT, NS_TS_EMIT + 1);
            g->t_forces  = NS_MS(NS_TS_FORCES, NS_TS_FORCES + 1);
            g->t_advect  = NS_MS(NS_TS_ADVECT, NS_TS_ADVECT + 1);
            g->t_project = NS_MS(NS_TS_PROJECT, NS_TS_PROJECT + 1);
            g->t_commit  = NS_MS(NS_TS_COMMIT, NS_TS_COMMIT + 1);
            g->t_step    = NS_MS(NS_TS_STEP, NS_TS_STEP + 1);
            #undef NS_MS
        }
    }
    return true;
}

/** @brief One blocking tile reset (mirror of ns_reset) — headless parity path. */
static inline bool nsgpu_reset_blocking(NsGpu* restrict g, const NsParams* restrict p) {
    vkBeginCommandBuffer(g->cmd, &(VkCommandBufferBeginInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT });
    nsgpu_record_reset(g, g->cmd, p);
    vkEndCommandBuffer(g->cmd);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1, .pCommandBuffers = &g->cmd };
    if (vkQueueSubmit(g->queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) return false;
    vkQueueWaitIdle(g->queue);
    return true;
}

/** @brief Download the GPU field buffers into a CPU SmokeTile (parity test):
 *         u/v/w and cell (density, temp) are compared bitwise against the CPU
 *         run. Blocking one-shot. */
static inline bool nsgpu_download(NsGpu* restrict g, SmokeTile* restrict out) {
    const uint32_t n = g->n;
    const size_t n3 = (size_t)n * n * n;
    const VkDeviceSize su = (VkDeviceSize)(n + 1) * n * n * 4;
    const VkDeviceSize sv = (VkDeviceSize)n * (n + 1) * n * 4;
    const VkDeviceSize sw = (VkDeviceSize)n * n * (n + 1) * 4;
    const VkDeviceSize sc = (VkDeviceSize)n3 * 8;
    const VkDeviceSize need = su + sv + sw + sc;
    if (g->rb_cap < need) {
        if (g->rb_mem) { if (g->rb_map) vkUnmapMemory(g->dev, g->rb_mem);
            vkDestroyBuffer(g->dev, g->rb, nullptr); vkFreeMemory(g->dev, g->rb_mem, nullptr); }
        VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = need, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
        if (vkCreateBuffer(g->dev, &bi, nullptr, &g->rb) != VK_SUCCESS) return false;
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(g->dev, g->rb, &mr);
        VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = nsgpu_find_mem(g->phys, mr.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
        if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g->dev, &ai, nullptr, &g->rb_mem) != VK_SUCCESS)
            return false;
        vkBindBufferMemory(g->dev, g->rb, g->rb_mem, 0);
        if (vkMapMemory(g->dev, g->rb_mem, 0, need, 0, &g->rb_map) != VK_SUCCESS) return false;
        g->rb_cap = need;
    }
    vkBeginCommandBuffer(g->cmd, &(VkCommandBufferBeginInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT });
    /* VkBufferCopy = { srcOffset, dstOffset, size }; each copy has its own
     * SOURCE buffer, so srcOffset is 0 and the dstOffset accumulates */
    VkBufferCopy r0 = { 0, 0, su };
    VkBufferCopy r1 = { 0, su, sv };
    VkBufferCopy r2 = { 0, su + sv, sw };
    VkBufferCopy r3 = { 0, su + sv + sw, sc };
    vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         1, &(VkMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                             .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT },
                         0, nullptr, 0, nullptr);
    vkCmdCopyBuffer(g->cmd, g->buf[0], g->rb, 1, &r0);
    vkCmdCopyBuffer(g->cmd, g->buf[1], g->rb, 1, &r1);
    vkCmdCopyBuffer(g->cmd, g->buf[2], g->rb, 1, &r2);
    vkCmdCopyBuffer(g->cmd, g->buf[3], g->rb, 1, &r3);
    vkEndCommandBuffer(g->cmd);
    vkQueueSubmit(g->queue, 1, &(VkSubmitInfo){ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1, .pCommandBuffers = &g->cmd }, VK_NULL_HANDLE);
    vkQueueWaitIdle(g->queue);
    const uint8_t* base = (const uint8_t*)g->rb_map;
    memcpy(out->u, base, su);
    memcpy(out->v, base + su, sv);
    memcpy(out->w, base + su + sv, sw);
    const float* cell = (const float*)(base + su + sv + sw);
    for (size_t i = 0; i < n3; ++i) {
        out->density[i] = cell[i * 2 + 0];
        out->temp[i] = cell[i * 2 + 1];
    }
    out->n = n;
    return true;
}

/** @brief Read the stats buffer (host-visible) — Q8 fixed-point mass for
 *         smoke_alive. Layout: int box[6] (0..23), uint maxv bits (24),
 *         uint mass_q (28) — see shaders/ns.comp Stats.
 *         Headless/blocking path only: there the caller has waited for the
 *         queue, so the single shared SSBO is safe to read directly. */
static inline double nsgpu_mass(NsGpu* restrict g) {
    if (!g->map[17]) return 0.0;
    const uint32_t* s = (const uint32_t*)((const uint8_t*)g->map[17] + 28);
    return (double)(*s) / 256.0;
}

/** @brief Create the per-slot stats readback buffer (2 slots x 64 B,
 *         host-visible + coherent, TRANSFER_DST). Recreated on every alloc. */
static inline bool nsgpu_stats_rb_alloc(NsGpu* restrict g) {
    if (g->stats_rb_mem) {
        if (g->stats_rb_map) vkUnmapMemory(g->dev, g->stats_rb_mem);
        vkDestroyBuffer(g->dev, g->stats_rb, nullptr);
        vkFreeMemory(g->dev, g->stats_rb_mem, nullptr);
        g->stats_rb = VK_NULL_HANDLE; g->stats_rb_mem = VK_NULL_HANDLE; g->stats_rb_map = nullptr;
    }
    g->stats_rb_valid[0] = g->stats_rb_valid[1] = false;
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = 2 * 64, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(g->dev, &bi, nullptr, &g->stats_rb) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(g->dev, g->stats_rb, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = nsgpu_find_mem(g->phys, mr.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    if (ai.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(g->dev, &ai, nullptr, &g->stats_rb_mem) != VK_SUCCESS) return false;
    if (vkBindBufferMemory(g->dev, g->stats_rb, g->stats_rb_mem, 0) != VK_SUCCESS) return false;
    if (vkMapMemory(g->dev, g->stats_rb_mem, 0, 2 * 64, 0, &g->stats_rb_map) != VK_SUCCESS) return false;
    memset(g->stats_rb_map, 0, 2 * 64);
    return true;
}

/** @brief Record the copy of the stats SSBO into per-frame slot `slot` — call
 *         in the frame cmd buffer right AFTER the NS step dispatches (and
 *         reset), so the copy sees this frame's writes via the barrier. */
static inline void nsgpu_record_stats_copy(NsGpu* restrict g, VkCommandBuffer cmd, uint32_t slot) {
    if (!g->stats_rb || !g->buf[17]) return;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                          1, &(VkMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                              .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                              .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT },
                          1, &(VkBufferMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                              .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                              .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                              .buffer = g->buf[17], .offset = 0, .size = 48 },
                          0, nullptr);
    vkCmdCopyBuffer(cmd, g->buf[17], g->stats_rb, 1,
                    &(VkBufferCopy){ .srcOffset = 0, .dstOffset = (VkDeviceSize)(slot & 1) * 64, .size = 48 });
    g->stats_rb_valid[slot & 1] = true;
}

/** @brief Mass from the per-slot readback — call on the CPU only after the
 *         host waited this slot's in-flight fence (renderer_begin_frame): the
 *         only other in-flight submission writes the OTHER slot, so this read
 *         cannot race the compute. Returns 0 until the slot was written once. */
static inline double nsgpu_mass_slot(const NsGpu* restrict g, uint32_t slot) {
    if (!g->stats_rb_map || !g->stats_rb_valid[slot & 1]) return 0.0;
    const uint32_t* s = (const uint32_t*)((const uint8_t*)g->stats_rb_map + (slot & 1) * 64 + 28);
    return (double)(*s) / 256.0;
}

static inline void nsgpu_destroy(NsGpu* restrict g) {
    if (!g->dev) return;
    vkDeviceWaitIdle(g->dev);
    for (int i = 0; i < NSGPU_NBUF; ++i)
        if (g->mem[i]) {
            if (g->map[i]) vkUnmapMemory(g->dev, g->mem[i]);
            vkDestroyBuffer(g->dev, g->buf[i], nullptr);
            vkFreeMemory(g->dev, g->mem[i], nullptr);
        }
    if (g->rb_mem) {
        if (g->rb_map) vkUnmapMemory(g->dev, g->rb_mem);
        vkDestroyBuffer(g->dev, g->rb, nullptr);
        vkFreeMemory(g->dev, g->rb_mem, nullptr);
    }
    if (g->stats_rb_mem) {
        if (g->stats_rb_map) vkUnmapMemory(g->dev, g->stats_rb_mem);
        vkDestroyBuffer(g->dev, g->stats_rb, nullptr);
        vkFreeMemory(g->dev, g->stats_rb_mem, nullptr);
        g->stats_rb = VK_NULL_HANDLE; g->stats_rb_mem = VK_NULL_HANDLE; g->stats_rb_map = nullptr;
    }
    if (g->noise_img) {
        vkDestroySampler(g->dev, g->noise_sampler, nullptr);
        vkDestroyImageView(g->dev, g->noise_view, nullptr);
        vkDestroyImage(g->dev, g->noise_img, nullptr);
        vkFreeMemory(g->dev, g->noise_mem, nullptr);
    }
    if (g->ts) vkDestroyQueryPool(g->dev, g->ts, nullptr);
    if (g->pipe) vkDestroyPipeline(g->dev, g->pipe, nullptr);
    if (g->layout) vkDestroyPipelineLayout(g->dev, g->layout, nullptr);
    if (g->dpool) vkDestroyDescriptorPool(g->dev, g->dpool, nullptr);
    if (g->dsl) vkDestroyDescriptorSetLayout(g->dev, g->dsl, nullptr);
    if (g->cmd && g->pool) vkFreeCommandBuffers(g->dev, g->pool, 1, &g->cmd);
    if (g->own_device) {
        if (g->pool) vkDestroyCommandPool(g->dev, g->pool, nullptr);
        vkDestroyDevice(g->dev, nullptr);
        if (g->inst) vkDestroyInstance(g->inst, nullptr);
    }
    memset(g, 0, sizeof *g);
}

#endif /* WOOL_RENDERER_VULKAN */
