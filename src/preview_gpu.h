/**
 * @file src/preview_gpu.h
 * @brief Wool's Vulkan preview path — loom's mesh pipeline pattern on the
 *        field backend's device (field/backend/vulkan_backend.h):
 *          - one offscreen MSAA colour + resolve + MSAA depth target,
 *          - one 2048² D32 directional shadow map (sun only),
 *          - Lambert + ambient + Blinn-Phong PBR-lite + 3x3 PCF (mesh.frag),
 *            unshadowed distance-attenuated point lights — identical to loom,
 *          - the resolved image is composited over the GUI inside the
 *            backend render pass, clipped to the viewport node via the SN
 *            stencil (overlay pass, same as loom),
 *        plus wool's two sanctioned EFFECT passes (see AGENTS.md carve-out):
 *          - sparks: GPU-analytic instanced billboards drawn in the mesh pass
 *            (spawn state uploaded per trigger; p += v·t, v.z -= g·t² in the
 *            vertex shader; zero per-frame CPU update),
 *          - smoke: an effects-local raymarch of the density tile, drawn as a
 *            fullscreen triangle in the backend render pass AFTER the overlay
 *            (premultiplied blend, SN-clipped, soft fade against the mesh
 *            pass's MSAA depth). Raymarching exists ONLY in this pass; the
 *            world surface stays extracted dual-grid meshes.
 *        If init fails (or WOOL_MESH_SW=1), wool falls back to the software
 *        overlay (preview_sw.h) and this path stays dormant.
 */
#pragma once

#if defined(WOOL_RENDERER_VULKAN)

#include "field/backend/vulkan_backend.h"
#include "geom.h"
#include "wmesh.h"
#include "effect.h"
#include "smoke.h"
#include "fxinst.h"    /* FxInst + WOOL_MAX_FX — preview_gpu_frame takes the instance array */

#include <time.h>

/* SPIR-V compiled at build time by the glslang submodule (CMakeLists.txt);
 * #embed paths are relative to this file. */
static const char pg_mesh_vert_spv_data[] = {
    #embed "../shaders/mesh.vert.spv"
    , 0
};
static const char pg_mesh_frag_spv_data[] = {
    #embed "../shaders/mesh.frag.spv"
    , 0
};
static const char pg_shadow_vert_spv_data[] = {
    #embed "../shaders/shadow.vert.spv"
    , 0
};
static const char pg_overlay_vert_spv_data[] = {
    #embed "../shaders/overlay.vert.spv"
    , 0
};
static const char pg_overlay_frag_spv_data[] = {
    #embed "../shaders/overlay.frag.spv"
    , 0
};
static const char pg_spark_vert_spv_data[] = {
    #embed "../shaders/spark.vert.spv"
    , 0
};
static const char pg_spark_frag_spv_data[] = {
    #embed "../shaders/spark.frag.spv"
    , 0
};
static const char pg_smoke_vert_spv_data[] = {
    #embed "../shaders/smoke.vert.spv"
    , 0
};
static const char pg_smoke_frag_spv_data[] = {
    #embed "../shaders/smoke.frag.spv"
    , 0
};

/** @brief Per-frame mesh UBO — MUST match shaders/mesh.vert + mesh.frag
 *         member-for-member (std140: mat4 64B, vec4 16B, no padding traps).
 *         pcols[i].w packs the point-light attenuation radius (r = 1 is
 *         exactly loom's att = I/(1+0.02 d²)); emis[] is wool's emissive
 *         extension (blast core = material 7). */
typedef struct {
    float vp[16];
    float light_vp[16];
    float sun[4];
    float view[4];
    float params[4];     /* x ambient, y debug mode, z time, w point-light count */
    float mats[8][4];    /* rgb albedo + a roughness */
    float points[4][4];  /* xyz world pos, w intensity */
    float pcols[4][4];   /* rgb colour, w attenuation radius */
    float emis[8][4];    /* rgb emissive, a strength */
} PGpuUBO;

/** @brief Spark-pass UBO — matches shaders/spark.vert. */
typedef struct {
    float vp[16];
    float time[4];       /* x effect time, y lifetime, z gravity */
    float col[4];        /* rgb spark colour */
    float camRight[4];   /* world-space screen-right per pixel */
    float camUp[4];      /* world-space screen-up per pixel */
} SparkUBO;

/** @brief Smoke-pass UBO — matches shaders/smoke.frag. */
typedef struct {
    float camU[4];       /* ux uy uz ox (screen-x row + origin) */
    float camV[4];       /* vx vy vz oy */
    float camW[4];       /* wx wy wz zr (depth row + half-range) */
    float boxMin[4];     /* smoke AABB min xyz, w sigma (extinction) */
    float boxMax[4];     /* smoke AABB max xyz, w step count (bounded) */
    float tint[4];       /* rgb smoke tint */
    float params[4];     /* x ambient, y sun intensity, z width, w height */
    float sun[4];        /* xyz dir toward sun, w intensity */
    float points[4][4];
    float pcols[4][4];   /* rgb + w radius */
} SmokeUBO;

/** @brief One host-visible buffer with one slot per frame in flight
 *         (renderer_begin_frame waits on the frame fence before we re-record,
 *         so slot f is safe to overwrite once the GPU finished that frame). */
typedef struct {
    VkBuffer       buf[VK_MAX_FRAMES_IN_FLIGHT];
    VkDeviceMemory mem[VK_MAX_FRAMES_IN_FLIGHT];
    void*          map[VK_MAX_FRAMES_IN_FLIGHT];
    VkDeviceSize   cap;
    uint32_t       rev[VK_MAX_FRAMES_IN_FLIGHT];  ///< mesh revision last copied into each slot
} PGMeshBuf;

typedef struct {
    bool     ok;
    uint32_t w, h;
    uint32_t frame_no;
    double   time;

    /* mesh descriptor: binding 0 UBO, binding 1 shadow sampler */
    VkDescriptorSetLayout dsl;
    VkDescriptorPool      pool;
    VkDescriptorSet       sets[VK_MAX_FRAMES_IN_FLIGHT];
    VkBuffer              ubo_buf[VK_MAX_FRAMES_IN_FLIGHT];
    VkDeviceMemory        ubo_mem[VK_MAX_FRAMES_IN_FLIGHT];
    void*                 ubo_map[VK_MAX_FRAMES_IN_FLIGHT];

    VkPipelineLayout mesh_layout;
    VkPipeline       mesh_pipeline;
    VkPipelineLayout shadow_layout;
    VkPipeline       shadow_pipeline;

    /* offscreen MSAA colour + MSAA depth (sampled by the smoke pass) + resolve */
    VkRenderPass  mesh_pass;
    VkFramebuffer mesh_fb;
    VkImage       color_img, depth_img, resolve_img;
    VkDeviceMemory color_mem, depth_mem, resolve_mem;
    VkImageView   color_view, depth_view, resolve_view;
    VkSampler     resolve_sampler, depth_sampler, sn_sampler;
    VkSampleCountFlagBits samples, depth_samples;

    /* directional shadow map */
    VkRenderPass  shadow_pass;
    VkFramebuffer shadow_fb;
    VkImage       shadow_img;
    VkDeviceMemory shadow_mem;
    VkImageView   shadow_view;
    VkSampler     shadow_sampler;
    uint32_t      shadow_size;

    /* overlay composite inside the backend render pass */
    VkDescriptorSetLayout overlay_dsl;
    VkPipelineLayout      overlay_layout;
    VkPipeline            overlay_pipeline;
    VkDescriptorSet       overlay_set;

    /* sparks: instanced billboards inside the mesh pass (one slot per FxInst) */
    VkDescriptorSetLayout spark_dsl;
    VkPipelineLayout      spark_layout;
    VkPipeline            spark_pipeline;
    VkBuffer              spark_ubo_buf[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    VkDeviceMemory        spark_ubo_mem[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    void*                 spark_ubo_map[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    VkDescriptorSet       spark_sets[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    PGMeshBuf             spark_buf;      /* WSpark records, uploaded per trigger (instances appended) */
    VkBuffer              quad_buf;       /* 6 x vec2 corners */
    VkDeviceMemory        quad_mem;
    void*                 quad_map;
    uint32_t              spark_count[WOOL_MAX_FX];   /* per-instance instance-count */
    uint32_t              spark_base[WOOL_MAX_FX];    /* per-instance firstInstance offset */

    /* smoke: fullscreen raymarch inside the backend render pass (one slot per FxInst) */
    VkDescriptorSetLayout smoke_dsl;
    VkPipelineLayout      smoke_layout;
    VkPipeline            smoke_pipeline;
    VkBuffer              smoke_ubo_buf[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    VkDeviceMemory        smoke_ubo_mem[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    void*                 smoke_ubo_map[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    VkDescriptorSet       smoke_sets[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    VkImage               dens_img[WOOL_MAX_FX];    /* R8, n^3 */
    VkDeviceMemory        dens_mem[WOOL_MAX_FX];
    VkImageView           dens_view[WOOL_MAX_FX];
    VkSampler             dens_sampler;
    VkBuffer              dens_stage[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];   /* per-slot staging for the 3D upload */
    VkDeviceMemory        dens_stage_mem[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    void*                 dens_stage_map[VK_MAX_FRAMES_IN_FLIGHT][WOOL_MAX_FX];
    uint32_t              dens_n[WOOL_MAX_FX];      /* texture resolution */
    uint32_t              dens_rev[WOOL_MAX_FX];    /* SmokeTile.rev last uploaded */
    VkImageLayout         dens_layout[WOOL_MAX_FX];
    bool                  smoke_on[WOOL_MAX_FX];    /* smoke drawn this frame */

    PGMeshBuf world, blast[WOOL_MAX_FX];
    WoolAabb  world_aabb;
    uint32_t  world_aabb_rev;
} PreviewGpu;

/* --- helpers ------------------------------------------------------------------ */

static inline bool pg_buffer(RendererContext* restrict ctx, VkDeviceSize size,
                             VkBufferUsageFlags usage,
                             VkBuffer* buf, VkDeviceMemory* mem, void** mapped) {
    if (*mem) {
        if (*mapped) vkUnmapMemory(ctx->device, *mem);
        vkDestroyBuffer(ctx->device, *buf, nullptr);
        vkFreeMemory(ctx->device, *mem, nullptr);
        *buf = VK_NULL_HANDLE; *mem = VK_NULL_HANDLE; *mapped = nullptr;
    }
    if (size == 0) size = 16;
    VkBufferCreateInfo bi = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(ctx->device, &bi, nullptr, buf) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(ctx->device, *buf, &mr);
    VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = vk_find_memory_type(ctx->physical_device, mr.memoryTypeBits,
                                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
    };
    if (ai.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(ctx->device, &ai, nullptr, mem) != VK_SUCCESS) return false;
    vkBindBufferMemory(ctx->device, *buf, *mem, 0);
    if (vkMapMemory(ctx->device, *mem, 0, size, 0, mapped) != VK_SUCCESS) return false;
    return true;
}

static inline bool pg_mesh_grow(RendererContext* restrict ctx, PGMeshBuf* restrict b,
                                VkDeviceSize need) {
    for (int f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        if (b->mem[f]) {
            vkDeviceWaitIdle(ctx->device);   /* wool has ≤3 buffers; a grow is rare — keep it simple */
            if (b->map[f]) vkUnmapMemory(ctx->device, b->mem[f]);
            vkDestroyBuffer(ctx->device, b->buf[f], nullptr);
            vkFreeMemory(ctx->device, b->mem[f], nullptr);
            b->buf[f] = VK_NULL_HANDLE; b->mem[f] = VK_NULL_HANDLE; b->map[f] = nullptr;
            b->rev[f] = 0;
        }
    }
    const VkDeviceSize cap = need * 2;
    for (int f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f)
        if (!pg_buffer(ctx, cap, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                       &b->buf[f], &b->mem[f], &b->map[f]))
            return false;
    b->cap = cap;
    return true;
}

/** @brief Upload one mesh into its per-frame slot if its revision moved. */
static inline uint32_t pg_upload(RendererContext* restrict ctx, PGMeshBuf* restrict b,
                                 const WMesh* restrict m, uint32_t f) {
    if (m->vert_count == 0) return 0;
    const VkDeviceSize need = (VkDeviceSize)m->vert_count * sizeof(WVertex);
    if (b->cap < need && !pg_mesh_grow(ctx, b, need)) return 0;
    if (b->rev[f] == m->revision && b->cap >= need) return 0;
    memcpy(b->map[f], m->v, (size_t)need);
    b->rev[f] = m->revision;
    return 1;
}

/* --- shadow map --------------------------------------------------------------- */

static inline bool pg_create_shadow(PreviewGpu* restrict g, RendererContext* restrict ctx) {
    VkDevice dev = ctx->device;
    g->shadow_size = 2048;
    VkImageCreateInfo ii = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_D32_SFLOAT,
        .extent = { g->shadow_size, g->shadow_size, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(dev, &ii, nullptr, &g->shadow_img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(dev, g->shadow_img, &mr);
    VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = vk_find_memory_type(ctx->physical_device, mr.memoryTypeBits,
                                               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    if (ai.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(dev, &ai, nullptr, &g->shadow_mem) != VK_SUCCESS) return false;
    vkBindImageMemory(dev, g->shadow_img, g->shadow_mem, 0);
    VkImageViewCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = g->shadow_img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_D32_SFLOAT,
        .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 },
    };
    if (vkCreateImageView(dev, &vi, nullptr, &g->shadow_view) != VK_SUCCESS) return false;
    VkSamplerCreateInfo si = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    if (vkCreateSampler(dev, &si, nullptr, &g->shadow_sampler) != VK_SUCCESS) return false;
    VkAttachmentDescription at = {
        .format = VK_FORMAT_D32_SFLOAT,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkAttachmentReference dref = { 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
                                .pDepthStencilAttachment = &dref };
    VkRenderPassCreateInfo rp = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &at,
        .subpassCount = 1, .pSubpasses = &sp,
    };
    if (vkCreateRenderPass(dev, &rp, nullptr, &g->shadow_pass) != VK_SUCCESS) return false;
    VkFramebufferCreateInfo fb = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = g->shadow_pass,
        .attachmentCount = 1, .pAttachments = &g->shadow_view,
        .width = g->shadow_size, .height = g->shadow_size, .layers = 1,
    };
    return vkCreateFramebuffer(dev, &fb, nullptr, &g->shadow_fb) == VK_SUCCESS;
}

/* --- offscreen targets ---------------------------------------------------------- */

static inline void pg_write_overlay(PreviewGpu* restrict g, RendererContext* restrict ctx) {
    VkDescriptorImageInfo ii[2] = {
        { g->resolve_sampler, g->resolve_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { g->sn_sampler, ctx->layers[R_LAYER_SN].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
    };
    VkWriteDescriptorSet ws[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->overlay_set,
          .dstBinding = 0, .descriptorCount = 1,
          .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii[0] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->overlay_set,
          .dstBinding = 1, .descriptorCount = 1,
          .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii[1] },
    };
    vkUpdateDescriptorSets(ctx->device, 2, ws, 0, nullptr);
}

static inline bool pg_create_targets(PreviewGpu* restrict g, RendererContext* restrict ctx,
                                     uint32_t w, uint32_t h) {
    VkDevice dev = ctx->device;
    if (g->mesh_fb) { vkDestroyFramebuffer(dev, g->mesh_fb, nullptr); g->mesh_fb = VK_NULL_HANDLE; }
    struct { VkImage* img; VkDeviceMemory* mem; VkImageView* view; } imgs[3] = {
        { &g->color_img, &g->color_mem, &g->color_view },
        { &g->depth_img, &g->depth_mem, &g->depth_view },
        { &g->resolve_img, &g->resolve_mem, &g->resolve_view },
    };
    for (int i = 0; i < 3; ++i) {
        if (*imgs[i].view) vkDestroyImageView(dev, *imgs[i].view, nullptr);
        if (*imgs[i].img)  vkDestroyImage(dev, *imgs[i].img, nullptr);
        if (*imgs[i].mem)  vkFreeMemory(dev, *imgs[i].mem, nullptr);
        *imgs[i].view = VK_NULL_HANDLE; *imgs[i].img = VK_NULL_HANDLE; *imgs[i].mem = VK_NULL_HANDLE;
    }
    const VkFormat color_fmt = VK_FORMAT_R8G8B8A8_UNORM;
    const VkFormat depth_fmt = VK_FORMAT_D32_SFLOAT;
    g->samples = ctx->msaa_samples;
    VkSampleCountFlagBits depth_ok = VK_SAMPLE_COUNT_1_BIT;
    {
        VkImageFormatProperties ifp;
        if (vkGetPhysicalDeviceImageFormatProperties(ctx->physical_device, depth_fmt,
                                                     VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                                                     VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, 0,
                                                     &ifp) == VK_SUCCESS)
            depth_ok = ifp.sampleCounts;
    }
    VkSampleCountFlagBits depth_samples = VK_SAMPLE_COUNT_1_BIT;
    for (VkSampleCountFlagBits s = VK_SAMPLE_COUNT_8_BIT; s > VK_SAMPLE_COUNT_1_BIT; s >>= 1)
        if ((g->samples & s) && (depth_ok & s)) { depth_samples = s; break; }
    g->depth_samples = depth_samples;
    for (int i = 0; i < 3; ++i) {
        const bool depth = i == 1;
        VkImageCreateInfo ii = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = depth ? depth_fmt : color_fmt,
            .extent = { w, h, 1 },
            .mipLevels = 1, .arrayLayers = 1,
            .samples = depth ? depth_samples : (i == 0 ? g->samples : VK_SAMPLE_COUNT_1_BIT),
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            /* depth is also SAMPLED by the smoke pass (soft depth fade);
             * storeOp STORE so the contents survive the pass */
            .usage = depth ? (VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                              VK_IMAGE_USAGE_SAMPLED_BIT)
                           : (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                              (i == 2 ? VK_IMAGE_USAGE_SAMPLED_BIT : 0)),
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        if (vkCreateImage(dev, &ii, nullptr, imgs[i].img) != VK_SUCCESS) return false;
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(dev, *imgs[i].img, &mr);
        VkMemoryAllocateInfo ai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = vk_find_memory_type(ctx->physical_device, mr.memoryTypeBits,
                                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
        };
        if (ai.memoryTypeIndex == UINT32_MAX) return false;
        if (vkAllocateMemory(dev, &ai, nullptr, imgs[i].mem) != VK_SUCCESS) return false;
        vkBindImageMemory(dev, *imgs[i].img, *imgs[i].mem, 0);
        VkImageViewCreateInfo vi = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = *imgs[i].img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = ii.format,
            .subresourceRange = { depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
                                  0, 1, 0, 1 },
        };
        if (vkCreateImageView(dev, &vi, nullptr, imgs[i].view) != VK_SUCCESS) return false;
    }
    VkAttachmentDescription at[3] = {
        { .format = color_fmt, .samples = g->samples,
          .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
          .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
          .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        { .format = color_fmt, .samples = VK_SAMPLE_COUNT_1_BIT,
          .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
          .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
          .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { .format = depth_fmt, .samples = depth_samples,
          .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
          .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
          .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL },
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference rref = { 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref,
        .pResolveAttachments = &rref, .pDepthStencilAttachment = &dref,
    };
    /* external dependency: the PREVIOUS frame's overlay pass reads the resolve
     * image and the smoke pass reads the depth image (both in SHADER_READ_ONLY);
     * this frame's pass rewrites both attachments — cover those reads too, or
     * with 2 frames in flight the passes race across command buffers */
    VkSubpassDependency dep = {
        .srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
    };
    VkRenderPassCreateInfo rp = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 3, .pAttachments = at,
        .subpassCount = 1, .pSubpasses = &sp,
        .dependencyCount = 1, .pDependencies = &dep,
    };
    if (g->mesh_pass) vkDestroyRenderPass(dev, g->mesh_pass, nullptr);
    if (vkCreateRenderPass(dev, &rp, nullptr, &g->mesh_pass) != VK_SUCCESS) return false;
    VkImageView views[3] = { g->color_view, g->resolve_view, g->depth_view };
    VkFramebufferCreateInfo fb = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = g->mesh_pass, .attachmentCount = 3, .pAttachments = views,
        .width = w, .height = h, .layers = 1,
    };
    if (vkCreateFramebuffer(dev, &fb, nullptr, &g->mesh_fb) != VK_SUCCESS) return false;
    g->w = w; g->h = h;
    if (g->overlay_set) pg_write_overlay(g, ctx);
    return true;
}
/* --- pipelines ------------------------------------------------------------------ */

static inline bool pg_create_pipelines(PreviewGpu* restrict g, RendererContext* restrict ctx) {
    VkDevice dev = ctx->device;

    /* mesh + shadow descriptor set layout: UBO (0) + shadow sampler (1) */
    VkDescriptorSetLayoutBinding b[2] = {
        { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
          VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
    };
    VkDescriptorSetLayoutCreateInfo dl = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = b,
    };
    if (vkCreateDescriptorSetLayout(dev, &dl, nullptr, &g->dsl) != VK_SUCCESS) return false;
    VkPushConstantRange pcr = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0, .size = 16,
    };
    VkPipelineLayoutCreateInfo mpl = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &g->dsl,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr,
    };
    if (vkCreatePipelineLayout(dev, &mpl, nullptr, &g->mesh_layout) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo spl = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &g->dsl,
    };
    if (vkCreatePipelineLayout(dev, &spl, nullptr, &g->shadow_layout) != VK_SUCCESS) return false;

    /* vertex input: loom's 64-byte SNVertex layout == wool's WVertex */
    VkVertexInputBindingDescription bind = {
        .binding = 0, .stride = sizeof(WVertex), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription attr[6] = {
        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT,    offsetof(WVertex, px) },
        { 1, 0, VK_FORMAT_R32G32B32_SFLOAT,    offsetof(WVertex, nx) },
        { 2, 0, VK_FORMAT_R32_UINT,            offsetof(WVertex, mat) },
        { 3, 0, VK_FORMAT_R32_UINT,            offsetof(WVertex, nblend) },
        { 4, 0, VK_FORMAT_R32G32B32A32_UINT,   offsetof(WVertex, bid) },
        { 5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(WVertex, bw) },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &bind,
        .vertexAttributeDescriptionCount = 6, .pVertexAttributeDescriptions = attr,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,   /* depth test handles occlusion; winding-independent */
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = g->samples,
    };
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS,
    };
    VkPipelineColorBlendAttachmentState blend_off = {
        .blendEnable = VK_FALSE,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo cb_off = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend_off,
    };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2, .pDynamicStates = dyn,
    };
    /* premultiplied blend used by overlay + sparks + smoke */
    VkPipelineColorBlendAttachmentState oblend = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };

    VkShaderModule vs = vk_create_shader_module(dev, (const uint32_t*)pg_mesh_vert_spv_data,
                                                sizeof(pg_mesh_vert_spv_data));
    VkShaderModule fs = vk_create_shader_module(dev, (const uint32_t*)pg_mesh_frag_spv_data,
                                                sizeof(pg_mesh_frag_spv_data));
    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkGraphicsPipelineCreateInfo gp = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pDepthStencilState = &ds,
        .pColorBlendState = &cb_off, .pDynamicState = &dy,
        .layout = g->mesh_layout, .renderPass = g->mesh_pass, .subpass = 0,
    };
    VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gp, nullptr, &g->mesh_pipeline);
    vkDestroyShaderModule(dev, vs, nullptr);
    vkDestroyShaderModule(dev, fs, nullptr);
    if (r != VK_SUCCESS) return false;

    /* shadow pipeline: vertex-only, same vertex input */
    VkShaderModule svs = vk_create_shader_module(dev, (const uint32_t*)pg_shadow_vert_spv_data,
                                                 sizeof(pg_shadow_vert_spv_data));
    VkPipelineShaderStageCreateInfo sstage = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = svs, .pName = "main",
    };
    VkGraphicsPipelineCreateInfo sg = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 1, .pStages = &sstage,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
        .pDepthStencilState = &ds,
        .pColorBlendState = &(VkPipelineColorBlendStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 0 },
        .pDynamicState = &dy,
        .layout = g->shadow_layout, .renderPass = g->shadow_pass, .subpass = 0,
    };
    r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &sg, nullptr, &g->shadow_pipeline);
    vkDestroyShaderModule(dev, svs, nullptr);
    if (r != VK_SUCCESS) return false;

    /* --- overlay pipeline (inside the backend render pass) --- */
    VkDescriptorSetLayoutBinding ob[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
    };
    VkDescriptorSetLayoutCreateInfo odl = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = ob,
    };
    if (vkCreateDescriptorSetLayout(dev, &odl, nullptr, &g->overlay_dsl) != VK_SUCCESS) return false;
    VkPushConstantRange opcr = { .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT, .offset = 0, .size = 16 };
    VkPipelineLayoutCreateInfo opl = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &g->overlay_dsl,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &opcr,
    };
    if (vkCreatePipelineLayout(dev, &opl, nullptr, &g->overlay_layout) != VK_SUCCESS) return false;
    VkVertexInputBindingDescription qbind = {
        .binding = 0, .stride = 4 * sizeof(float), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription qattr[2] = {
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32_SFLOAT, 2 * sizeof(float) },
    };
    VkPipelineVertexInputStateCreateInfo qvi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &qbind,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = qattr,
    };
    VkShaderModule ovs = vk_create_shader_module(dev, (const uint32_t*)pg_overlay_vert_spv_data,
                                                 sizeof(pg_overlay_vert_spv_data));
    VkShaderModule ofs = vk_create_shader_module(dev, (const uint32_t*)pg_overlay_frag_spv_data,
                                                 sizeof(pg_overlay_frag_spv_data));
    VkPipelineShaderStageCreateInfo ostages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = ovs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = ofs, .pName = "main" },
    };
    VkGraphicsPipelineCreateInfo ogp = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = ostages,
        .pVertexInputState = &qvi, .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &(VkPipelineRasterizationStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f },
        .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = ctx->msaa_samples },
        .pDepthStencilState = &(VkPipelineDepthStencilStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO },
        .pColorBlendState = &(VkPipelineColorBlendStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &oblend },
        .pDynamicState = &dy,
        .layout = g->overlay_layout, .renderPass = ctx->render_pass, .subpass = 0,
    };
    r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ogp, nullptr, &g->overlay_pipeline);
    vkDestroyShaderModule(dev, ovs, nullptr);
    vkDestroyShaderModule(dev, ofs, nullptr);
    if (r != VK_SUCCESS) return false;

    /* --- spark pipeline (inside the mesh pass, after opaque) --- */
    VkDescriptorSetLayoutBinding sb = {
        0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr,
    };
    VkDescriptorSetLayoutCreateInfo sdl = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &sb,
    };
    if (vkCreateDescriptorSetLayout(dev, &sdl, nullptr, &g->spark_dsl) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo skpl = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &g->spark_dsl,
    };
    if (vkCreatePipelineLayout(dev, &skpl, nullptr, &g->spark_layout) != VK_SUCCESS) return false;
    /* binding 0: WSpark records, per-instance; binding 1: quad corners, per-vertex */
    VkVertexInputBindingDescription sbind[2] = {
        { 0, sizeof(WSpark), VK_VERTEX_INPUT_RATE_INSTANCE },
        { 1, 2 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX },
    };
    VkVertexInputAttributeDescription sattr[5] = {
        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(WSpark, pos) },
        { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(WSpark, dir) },
        { 2, 0, VK_FORMAT_R32G32_SFLOAT,   offsetof(WSpark, speed) },
        { 3, 0, VK_FORMAT_R32_UINT,        offsetof(WSpark, seed) },
        { 5, 1, VK_FORMAT_R32G32_SFLOAT,   0 },
    };
    VkPipelineVertexInputStateCreateInfo svi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 2, .pVertexBindingDescriptions = sbind,
        .vertexAttributeDescriptionCount = 5, .pVertexAttributeDescriptions = sattr,
    };
    VkShaderModule kvs = vk_create_shader_module(dev, (const uint32_t*)pg_spark_vert_spv_data,
                                                 sizeof(pg_spark_vert_spv_data));
    VkShaderModule kfs = vk_create_shader_module(dev, (const uint32_t*)pg_spark_frag_spv_data,
                                                 sizeof(pg_spark_frag_spv_data));
    VkPipelineShaderStageCreateInfo kstages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = kvs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = kfs, .pName = "main" },
    };
    VkPipelineDepthStencilStateCreateInfo kds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_FALSE,   /* emissive, no occlusion write */
        .depthCompareOp = VK_COMPARE_OP_LESS,
    };
    VkGraphicsPipelineCreateInfo kgp = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = kstages,
        .pVertexInputState = &svi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pDepthStencilState = &kds,
        .pColorBlendState = &(VkPipelineColorBlendStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &oblend },
        .pDynamicState = &dy,
        .layout = g->spark_layout, .renderPass = g->mesh_pass, .subpass = 0,
    };
    r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &kgp, nullptr, &g->spark_pipeline);
    vkDestroyShaderModule(dev, kvs, nullptr);
    vkDestroyShaderModule(dev, kfs, nullptr);
    if (r != VK_SUCCESS) return false;

    /* --- smoke pipeline (inside the backend render pass, after the overlay) --- */
    VkDescriptorSetLayoutBinding mb[4] = {
        { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        { 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
    };
    VkDescriptorSetLayoutCreateInfo mdl = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 4, .pBindings = mb,
    };
    if (vkCreateDescriptorSetLayout(dev, &mdl, nullptr, &g->smoke_dsl) != VK_SUCCESS) return false;
    VkPushConstantRange mpcr = { .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT, .offset = 0, .size = 16 };
    VkPipelineLayoutCreateInfo mpl2 = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &g->smoke_dsl,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &mpcr,
    };
    if (vkCreatePipelineLayout(dev, &mpl2, nullptr, &g->smoke_layout) != VK_SUCCESS) return false;
    VkPipelineVertexInputStateCreateInfo mvi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,   /* fullscreen triangle */
    };
    VkShaderModule mvs = vk_create_shader_module(dev, (const uint32_t*)pg_smoke_vert_spv_data,
                                                 sizeof(pg_smoke_vert_spv_data));
    VkShaderModule mfs = vk_create_shader_module(dev, (const uint32_t*)pg_smoke_frag_spv_data,
                                                 sizeof(pg_smoke_frag_spv_data));
    VkPipelineShaderStageCreateInfo mstages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = mvs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = mfs, .pName = "main" },
    };
    VkGraphicsPipelineCreateInfo mgp = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = mstages,
        .pVertexInputState = &mvi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = ctx->msaa_samples },
        .pDepthStencilState = &(VkPipelineDepthStencilStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO },
        .pColorBlendState = &(VkPipelineColorBlendStateCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &oblend },   /* premultiplied absorption */
        .pDynamicState = &dy,
        .layout = g->smoke_layout, .renderPass = ctx->render_pass, .subpass = 0,
    };
    r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &mgp, nullptr, &g->smoke_pipeline);
    vkDestroyShaderModule(dev, mvs, nullptr);
    vkDestroyShaderModule(dev, mfs, nullptr);
    if (r != VK_SUCCESS) return false;

    /* --- descriptor pool + sets --- */
    VkDescriptorPoolSize ps[2] = {
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4 * VK_MAX_FRAMES_IN_FLIGHT },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8 * VK_MAX_FRAMES_IN_FLIGHT + 4 },
    };
    VkDescriptorPoolCreateInfo dp = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = (1 + 2 * WOOL_MAX_FX) * VK_MAX_FRAMES_IN_FLIGHT + 1,
        .poolSizeCount = 2, .pPoolSizes = ps,
    };
    if (vkCreateDescriptorPool(dev, &dp, nullptr, &g->pool) != VK_SUCCESS) return false;
    {
        VkDescriptorSetLayout layouts[VK_MAX_FRAMES_IN_FLIGHT];
        for (int i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) layouts[i] = g->dsl;
        VkDescriptorSetAllocateInfo sa = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = g->pool, .descriptorSetCount = VK_MAX_FRAMES_IN_FLIGHT,
            .pSetLayouts = layouts,
        };
        if (vkAllocateDescriptorSets(dev, &sa, g->sets) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayout layouts[VK_MAX_FRAMES_IN_FLIGHT * WOOL_MAX_FX];
        for (int i = 0; i < VK_MAX_FRAMES_IN_FLIGHT * WOOL_MAX_FX; ++i) layouts[i] = g->spark_dsl;
        VkDescriptorSetAllocateInfo sa = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = g->pool,
            .descriptorSetCount = VK_MAX_FRAMES_IN_FLIGHT * WOOL_MAX_FX,
            .pSetLayouts = layouts,
        };
        if (vkAllocateDescriptorSets(dev, &sa, &g->spark_sets[0][0]) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayout layouts[VK_MAX_FRAMES_IN_FLIGHT * WOOL_MAX_FX];
        for (int i = 0; i < VK_MAX_FRAMES_IN_FLIGHT * WOOL_MAX_FX; ++i) layouts[i] = g->smoke_dsl;
        VkDescriptorSetAllocateInfo sa = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = g->pool,
            .descriptorSetCount = VK_MAX_FRAMES_IN_FLIGHT * WOOL_MAX_FX,
            .pSetLayouts = layouts,
        };
        if (vkAllocateDescriptorSets(dev, &sa, &g->smoke_sets[0][0]) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetAllocateInfo sa = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = g->pool, .descriptorSetCount = 1, .pSetLayouts = &g->overlay_dsl,
        };
        if (vkAllocateDescriptorSets(dev, &sa, &g->overlay_set) != VK_SUCCESS) return false;
    }

    /* samplers + per-frame UBOs */
    VkSamplerCreateInfo rsi = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    if (vkCreateSampler(dev, &rsi, nullptr, &g->resolve_sampler) != VK_SUCCESS) return false;
    if (vkCreateSampler(dev, &rsi, nullptr, &g->sn_sampler) != VK_SUCCESS) return false;
    if (vkCreateSampler(dev, &rsi, nullptr, &g->depth_sampler) != VK_SUCCESS) return false;
    VkSamplerCreateInfo dsi = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .minLod = 0, .maxLod = 0,
    };
    if (vkCreateSampler(dev, &dsi, nullptr, &g->dens_sampler) != VK_SUCCESS) return false;
    for (int i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (!pg_buffer(ctx, sizeof(PGpuUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                       &g->ubo_buf[i], &g->ubo_mem[i], &g->ubo_map[i])) return false;
        for (int k = 0; k < WOOL_MAX_FX; ++k) {
            if (!pg_buffer(ctx, sizeof(SparkUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                           &g->spark_ubo_buf[i][k], &g->spark_ubo_mem[i][k], &g->spark_ubo_map[i][k])) return false;
            if (!pg_buffer(ctx, sizeof(SmokeUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                           &g->smoke_ubo_buf[i][k], &g->smoke_ubo_mem[i][k], &g->smoke_ubo_map[i][k])) return false;
        }
    }
    /* mesh sets: UBO + shadow sampler; spark sets: UBO (one per instance slot) */
    for (int i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VkDescriptorBufferInfo bi = { g->ubo_buf[i], 0, sizeof(PGpuUBO) };
        VkDescriptorImageInfo sii = { g->shadow_sampler, g->shadow_view,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet ws[2] = {
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->sets[i],
              .dstBinding = 0, .descriptorCount = 1,
              .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi },
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->sets[i],
              .dstBinding = 1, .descriptorCount = 1,
              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &sii },
        };
        vkUpdateDescriptorSets(dev, 2, ws, 0, nullptr);
        for (int k = 0; k < WOOL_MAX_FX; ++k) {
            VkDescriptorBufferInfo kbi = { g->spark_ubo_buf[i][k], 0, sizeof(SparkUBO) };
            VkWriteDescriptorSet kws = {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->spark_sets[i][k],
                .dstBinding = 0, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &kbi,
            };
            vkUpdateDescriptorSets(dev, 1, &kws, 0, nullptr);
        }
    }
    /* spark quad corners */
    if (!pg_buffer(ctx, 6 * 2 * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                   &g->quad_buf, &g->quad_mem, &g->quad_map)) return false;
    {
        static const float corners[6][2] = {
            { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { -1, 1 },
        };
        memcpy(g->quad_map, corners, sizeof corners);
    }
    /* smoke density staging buffers (own, per frame slot AND instance slot, so
     * layer uploads can't clobber them and in-flight frames don't race) */
    for (int i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i)
        for (int k = 0; k < WOOL_MAX_FX; ++k)
            if (!pg_buffer(ctx, 64u * 64u * 64u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                           &g->dens_stage[i][k], &g->dens_stage_mem[i][k], &g->dens_stage_map[i][k])) return false;
    for (int k = 0; k < WOOL_MAX_FX; ++k) g->dens_layout[k] = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

/* --- density 3D texture ---------------------------------------------------------- */

static inline void pg_destroy_density(PreviewGpu* restrict g, RendererContext* restrict ctx, int slot) {
    VkDevice dev = ctx->device;
    if (g->dens_view[slot]) vkDestroyImageView(dev, g->dens_view[slot], nullptr);
    if (g->dens_img[slot])  vkDestroyImage(dev, g->dens_img[slot], nullptr);
    if (g->dens_mem[slot])  vkFreeMemory(dev, g->dens_mem[slot], nullptr);
    g->dens_view[slot] = VK_NULL_HANDLE; g->dens_img[slot] = VK_NULL_HANDLE; g->dens_mem[slot] = VK_NULL_HANDLE;
    g->dens_n[slot] = 0; g->dens_rev[slot] = 0;
}

static inline bool pg_create_density(PreviewGpu* restrict g, RendererContext* restrict ctx,
                                     uint32_t n, int slot) {
    VkDevice dev = ctx->device;
    pg_destroy_density(g, ctx, slot);
    VkImageCreateInfo ii = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_3D,
        .format = VK_FORMAT_R8_UNORM,
        .extent = { n, n, n },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(dev, &ii, nullptr, &g->dens_img[slot]) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(dev, g->dens_img[slot], &mr);
    VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = vk_find_memory_type(ctx->physical_device, mr.memoryTypeBits,
                                               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    if (ai.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(dev, &ai, nullptr, &g->dens_mem[slot]) != VK_SUCCESS) return false;
    vkBindImageMemory(dev, g->dens_img[slot], g->dens_mem[slot], 0);
    VkImageViewCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = g->dens_img[slot], .viewType = VK_IMAGE_VIEW_TYPE_3D,
        .format = VK_FORMAT_R8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    if (vkCreateImageView(dev, &vi, nullptr, &g->dens_view[slot]) != VK_SUCCESS) return false;
    g->dens_n[slot] = n;
    g->dens_layout[slot] = VK_IMAGE_LAYOUT_UNDEFINED;
    /* (re)write this slot's smoke descriptor sets: UBO + density + mesh depth + SN */
    for (int i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VkDescriptorBufferInfo bi = { g->smoke_ubo_buf[i][slot], 0, sizeof(SmokeUBO) };
        VkDescriptorImageInfo di = { g->dens_sampler, g->dens_view[slot],
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo xi = { g->depth_sampler, g->depth_view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo si = { g->sn_sampler, ctx->layers[R_LAYER_SN].view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet ws[4] = {
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->smoke_sets[i][slot],
              .dstBinding = 0, .descriptorCount = 1,
              .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi },
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->smoke_sets[i][slot],
              .dstBinding = 1, .descriptorCount = 1,
              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &di },
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->smoke_sets[i][slot],
              .dstBinding = 2, .descriptorCount = 1,
              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &xi },
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->smoke_sets[i][slot],
              .dstBinding = 3, .descriptorCount = 1,
              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si },
        };
        vkUpdateDescriptorSets(dev, 4, ws, 0, nullptr);
    }
    return true;
}

/** @brief Upload the smoke density tile into the 3D texture, RECORDED INTO
 *         THE FRAME'S OWN COMMAND BUFFER (no one-time submit): with 2 frames in
 *         flight a separately submitted copy can race the previous frame's
 *         smoke-pass read of the same image. The staging buffer is per frame
 *         slot (frame f's slot is only reused after its fence was waited on in
 *         renderer_begin_frame), so the memcpy is safe too. Density is float;
 *         the texture is R8, so scale 0..1 -> 0..255 and clamp. */
static inline void pg_upload_density(PreviewGpu* restrict g, RendererContext* restrict ctx,
                                     const SmokeTile* restrict s, uint32_t f, int slot) {
    if (!g->dens_img[slot] || s->n != g->dens_n[slot]) return;
    if (s->rev == g->dens_rev[slot]) return;
    g->dens_rev[slot] = s->rev;
    VkCommandBuffer cmd = ctx->command_buffers[f];
    /* the OTHER frame-in-flight slot may still be executing last frame's smoke
     * pass, which samples dens_img — wait for its fence before transitioning
     * the image layout (renderer_begin_frame only waited on slot f) */
    vkWaitForFences(ctx->device, 1,
                    &ctx->in_flight_fences[(f + 1) % VK_MAX_FRAMES_IN_FLIGHT],
                    VK_TRUE, UINT64_MAX);
    const size_t n3 = (size_t)s->n * s->n * s->n;
    uint8_t* dst = (uint8_t*)g->dens_stage_map[f][slot];
    for (size_t i = 0; i < n3; ++i) {
        float d = s->density[i];
        dst[i] = (uint8_t)(d <= 0.0f ? 0 : d >= 1.0f ? 255 : (int)(d * 255.0f + 0.5f));
    }
    VkImageMemoryBarrier bar = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = g->dens_layout[slot] == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                         ? VK_ACCESS_SHADER_READ_BIT : 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = g->dens_layout[slot],
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = g->dens_img[slot],
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &bar);
    VkBufferImageCopy region = {
        .bufferOffset = 0, .bufferRowLength = 0, .bufferImageHeight = 0,
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageOffset = { 0, 0, 0 },
        .imageExtent = { s->n, s->n, s->n },
    };
    vkCmdCopyBufferToImage(cmd, g->dens_stage[f][slot], g->dens_img[slot],
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &bar);
    g->dens_layout[slot] = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}
/* --- init / resize / destroy ------------------------------------------------------ */

static inline bool preview_gpu_init(PreviewGpu* g, RendererContext* ctx, uint32_t w, uint32_t h) {
    memset(g, 0, sizeof(*g));
    if (!pg_create_shadow(g, ctx)) return false;
    if (!pg_create_targets(g, ctx, w, h)) return false;
    if (!pg_create_pipelines(g, ctx)) return false;
    pg_write_overlay(g, ctx);
    g->ok = true;
    WOOL_LOG("[wool] preview GPU path ready: offscreen %ux%u MSAA x%u, shadow %u^2, "
             "spark+smoke effect passes\n", w, h, (unsigned)ctx->msaa_samples, g->shadow_size);
    return true;
}

static inline void preview_gpu_resize(PreviewGpu* g, RendererContext* ctx, uint32_t w, uint32_t h) {
    if (!g->ok) return;
    if (w == g->w && h == g->h) return;
    vkDeviceWaitIdle(ctx->device);
    if (!pg_create_targets(g, ctx, w, h)) {
        WOOL_ERR("[wool] offscreen resize failed — GPU preview disabled\n");
        g->ok = false;
    }
    /* the smoke sets bind the depth view — rewrite them after the targets moved */
    for (int k = 0; k < WOOL_MAX_FX; ++k)
        if (g->ok && g->dens_img[k]) pg_create_density(g, ctx, g->dens_n[k], k);
}

static inline void preview_gpu_destroy(PreviewGpu* g, RendererContext* ctx) {
    if (!g->ok) return;
    vkDeviceWaitIdle(ctx->device);
    VkDevice dev = ctx->device;
    for (int f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        for (int k = 0; k < WOOL_MAX_FX + 2; ++k) {
            PGMeshBuf* b = k == 0 ? &g->world : k == 1 ? &g->spark_buf : &g->blast[k - 2];
            if (b->map[f]) vkUnmapMemory(dev, b->mem[f]);
            vkDestroyBuffer(dev, b->buf[f], nullptr);
            vkFreeMemory(dev, b->mem[f], nullptr);
        }
        if (g->ubo_map[f]) vkUnmapMemory(dev, g->ubo_mem[f]);
        vkDestroyBuffer(dev, g->ubo_buf[f], nullptr);
        vkFreeMemory(dev, g->ubo_mem[f], nullptr);
        for (int k = 0; k < WOOL_MAX_FX; ++k) {
            if (g->spark_ubo_map[f][k]) vkUnmapMemory(dev, g->spark_ubo_mem[f][k]);
            vkDestroyBuffer(dev, g->spark_ubo_buf[f][k], nullptr);
            vkFreeMemory(dev, g->spark_ubo_mem[f][k], nullptr);
            if (g->smoke_ubo_map[f][k]) vkUnmapMemory(dev, g->smoke_ubo_mem[f][k]);
            vkDestroyBuffer(dev, g->smoke_ubo_buf[f][k], nullptr);
            vkFreeMemory(dev, g->smoke_ubo_mem[f][k], nullptr);
            if (g->dens_stage_map[f][k]) vkUnmapMemory(dev, g->dens_stage_mem[f][k]);
            vkDestroyBuffer(dev, g->dens_stage[f][k], nullptr);
            vkFreeMemory(dev, g->dens_stage_mem[f][k], nullptr);
        }
    }
    if (g->quad_map) vkUnmapMemory(dev, g->quad_mem);
    vkDestroyBuffer(dev, g->quad_buf, nullptr);
    vkFreeMemory(dev, g->quad_mem, nullptr);
    for (int k = 0; k < WOOL_MAX_FX; ++k) pg_destroy_density(g, ctx, k);
    vkDestroySampler(dev, g->resolve_sampler, nullptr);
    vkDestroySampler(dev, g->sn_sampler, nullptr);
    vkDestroySampler(dev, g->depth_sampler, nullptr);
    vkDestroySampler(dev, g->dens_sampler, nullptr);
    vkDestroySampler(dev, g->shadow_sampler, nullptr);
    vkDestroyImageView(dev, g->shadow_view, nullptr);
    vkDestroyImage(dev, g->shadow_img, nullptr);
    vkFreeMemory(dev, g->shadow_mem, nullptr);
    vkDestroyFramebuffer(dev, g->shadow_fb, nullptr);
    vkDestroyRenderPass(dev, g->shadow_pass, nullptr);
    vkDestroyImageView(dev, g->color_view, nullptr);
    vkDestroyImageView(dev, g->depth_view, nullptr);
    vkDestroyImageView(dev, g->resolve_view, nullptr);
    vkDestroyImage(dev, g->color_img, nullptr);
    vkDestroyImage(dev, g->depth_img, nullptr);
    vkDestroyImage(dev, g->resolve_img, nullptr);
    vkFreeMemory(dev, g->color_mem, nullptr);
    vkFreeMemory(dev, g->depth_mem, nullptr);
    vkFreeMemory(dev, g->resolve_mem, nullptr);
    vkDestroyFramebuffer(dev, g->mesh_fb, nullptr);
    vkDestroyRenderPass(dev, g->mesh_pass, nullptr);
    vkDestroyPipeline(dev, g->mesh_pipeline, nullptr);
    vkDestroyPipeline(dev, g->shadow_pipeline, nullptr);
    vkDestroyPipeline(dev, g->overlay_pipeline, nullptr);
    vkDestroyPipeline(dev, g->spark_pipeline, nullptr);
    vkDestroyPipeline(dev, g->smoke_pipeline, nullptr);
    vkDestroyPipelineLayout(dev, g->mesh_layout, nullptr);
    vkDestroyPipelineLayout(dev, g->shadow_layout, nullptr);
    vkDestroyPipelineLayout(dev, g->overlay_layout, nullptr);
    vkDestroyPipelineLayout(dev, g->spark_layout, nullptr);
    vkDestroyPipelineLayout(dev, g->smoke_layout, nullptr);
    vkDestroyDescriptorSetLayout(dev, g->dsl, nullptr);
    vkDestroyDescriptorSetLayout(dev, g->overlay_dsl, nullptr);
    vkDestroyDescriptorSetLayout(dev, g->spark_dsl, nullptr);
    vkDestroyDescriptorSetLayout(dev, g->smoke_dsl, nullptr);
    vkDestroyDescriptorPool(dev, g->pool, nullptr);
    memset(g, 0, sizeof(*g));
}

/* --- per-frame -------------------------------------------------------------------- */

static inline void preview_gpu_frame(PreviewGpu* g, RendererContext* ctx,
                                     const WoolCam* cam, const WoolLight* light,
                                     const WoolPointLight* points, uint32_t npoints,
                                     const WoolMaterial mats[WOOL_MAT_MAX],
                                     const WMesh* world,
                                     const Effect* fx, const FxInst* inst, uint32_t ninst,
                                     uint32_t vp_node) {
    (void)vp_node;
    if (!g->ok) return;
    const uint32_t f = ctx->current_frame;
    VkCommandBuffer cmd = ctx->command_buffers[f];
    g->time += 1.0 / 60.0;
    /* WOOL_DUMP_MESH=<path>: on frame 4, read back the resolved mesh image and
     * write it as a PPM — splits "mesh pass rendered nothing" from "the overlay
     * composite dropped it". */
    if (g->frame_no == 10 && getenv("WOOL_DUMP_MESH")) {
        const char* p = getenv("WOOL_DUMP_MESH");
        /* one-time cb: transition resolve to TRANSFER_SRC, copy to a host buffer */
        VkDevice dev = ctx->device;
        VkBuffer rb = VK_NULL_HANDLE; VkDeviceMemory rbm = VK_NULL_HANDLE; void* rmap = nullptr;
        if (pg_buffer(ctx, (VkDeviceSize)g->w * g->h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      &rb, &rbm, &rmap)) {
            VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                .commandPool = ctx->command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
            VkCommandBuffer c2;
            if (vkAllocateCommandBuffers(dev, &cai, &c2) == VK_SUCCESS) {
                vkBeginCommandBuffer(c2, &(VkCommandBufferBeginInfo){ .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                    .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT });
                VkImageMemoryBarrier b1 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                    .srcAccessMask = VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                    .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = g->resolve_img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                vkCmdPipelineBarrier(c2, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                     0, nullptr, 0, nullptr, 1, &b1);
                VkBufferImageCopy rg = { .bufferOffset = 0, .bufferRowLength = 0, .bufferImageHeight = 0,
                    .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageOffset = { 0, 0, 0 },
                    .imageExtent = { g->w, g->h, 1 } };
                vkCmdCopyImageToBuffer(c2, g->resolve_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &rg);
                b1.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b1.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                b1.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; b1.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                vkCmdPipelineBarrier(c2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                                     0, nullptr, 0, nullptr, 1, &b1);
                vkEndCommandBuffer(c2);
                vkQueueSubmit(ctx->graphics_queue, 1, &(VkSubmitInfo){ .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                    .commandBufferCount = 1, .pCommandBuffers = &c2 }, VK_NULL_HANDLE);
                vkQueueWaitIdle(ctx->graphics_queue);
                vkFreeCommandBuffers(dev, ctx->command_pool, 1, &c2);
                FILE* fp = fopen(p, "wb");
                if (fp) {
                    fprintf(fp, "P6\n%u %u\n255\n", g->w, g->h);
                    const uint8_t* px = (const uint8_t*)rmap;
                    for (uint32_t i = 0; i < g->w * g->h; ++i)
                        fwrite(&px[i * 4], 1, 3, fp);   /* RGBA -> RGB */
                    fclose(fp);
                    WOOL_ERR("[wool] dumped mesh resolve to %s\n", p);
                }
            }
            if (rmap) vkUnmapMemory(dev, rbm);
            vkDestroyBuffer(dev, rb, nullptr);
            vkFreeMemory(dev, rbm, nullptr);
        }
    }
    ++g->frame_no;

    /* --- mesh UBO --- */
    PGpuUBO* ubo = (PGpuUBO*)g->ubo_map[f];
    wool_cam_vp(cam, ubo->vp);
    if (world->revision != g->world_aabb_rev) {
        wool_mesh_aabb(world, &g->world_aabb);
        g->world_aabb_rev = world->revision;
    }
    wool_light_matrix(light, g->world_aabb.lox, g->world_aabb.loy, g->world_aabb.loz,
                      g->world_aabb.hix, g->world_aabb.hiy, g->world_aabb.hiz,
                      ubo->light_vp);
    ubo->sun[0] = light->dx; ubo->sun[1] = light->dy; ubo->sun[2] = light->dz;
    ubo->sun[3] = light->intensity;
    const float wl = sqrtf(cam->wx * cam->wx + cam->wy * cam->wy + cam->wz * cam->wz);
    ubo->view[0] = -cam->wx / wl; ubo->view[1] = -cam->wy / wl; ubo->view[2] = -cam->wz / wl;
    ubo->view[3] = 0.0f;
    ubo->params[0] = light->ambient;
    ubo->params[1] = 0.0f;   /* lit mode */
    ubo->params[2] = (float)g->time;
    ubo->params[3] = (float)(npoints > WOOL_MAX_POINT_LIGHTS ? WOOL_MAX_POINT_LIGHTS : npoints);
    for (int i = 0; i < WOOL_MAT_MAX; ++i) {
        ubo->mats[i][0] = mats[i].r; ubo->mats[i][1] = mats[i].g;
        ubo->mats[i][2] = mats[i].b; ubo->mats[i][3] = mats[i].rough;
        ubo->emis[i][0] = mats[i].r; ubo->emis[i][1] = mats[i].g;
        ubo->emis[i][2] = mats[i].b; ubo->emis[i][3] = mats[i].emis;   /* emissive colour = albedo */
    }
    for (int i = 0; i < WOOL_MAX_POINT_LIGHTS; ++i) {
        if (i < (int)npoints) {
            ubo->points[i][0] = points[i].x; ubo->points[i][1] = points[i].y;
            ubo->points[i][2] = points[i].z; ubo->points[i][3] = points[i].intensity;
            ubo->pcols[i][0] = points[i].r; ubo->pcols[i][1] = points[i].g;
            ubo->pcols[i][2] = points[i].b; ubo->pcols[i][3] = points[i].radius;
        } else {
            memset(ubo->points[i], 0, sizeof ubo->points[i]);
            memset(ubo->pcols[i], 0, sizeof ubo->pcols[i]);
        }
    }

    /* --- uploads (revision-gated) --- */
    pg_upload(ctx, &g->world, world, f);
    for (uint32_t i = 0; i < ninst; ++i) {
        const FxInst* in = &inst[i];
        if (!in->view.active) continue;
        if (effect_blast_radius_at(fx, &in->view) > 0.0f && !in->blast_mesh.empty)
            pg_upload(ctx, &g->blast[i], &in->blast_mesh, f);
    }

    /* sparks: upload each playing instance's spawn set (appended into the shared
     * spark buffer; drawn per instance with a firstInstance offset) */
    uint32_t spark_total = 0;
    for (uint32_t i = 0; i < ninst && i < WOOL_MAX_FX; ++i) {
        g->spark_count[i] = 0;
        g->spark_base[i] = spark_total;
        const FxInst* in = &inst[i];
        if (in->view.active && fx->sparks.enabled && in->sparks && fx->sparks.count > 0) {
            spark_total += fx->sparks.count;
            g->spark_count[i] = fx->sparks.count;
        }
    }
    if (spark_total > 0) {
        const VkDeviceSize need = (VkDeviceSize)spark_total * sizeof(WSpark);
        if (g->spark_buf.cap < need) pg_mesh_grow(ctx, &g->spark_buf, need);
        if (g->spark_buf.cap >= need) {
            /* size is authored in world units; the billboard expands in pixels,
             * so scale to pixels here (camRight/camUp are world-per-pixel) */
            const float px_scale = 24.0f;
            for (uint32_t i = 0; i < ninst && i < WOOL_MAX_FX; ++i) {
                const FxInst* in = &inst[i];
                if (!g->spark_count[i]) continue;
                WSpark* dst = (WSpark*)g->spark_buf.map[f] + g->spark_base[i];
                for (uint32_t k = 0; k < g->spark_count[i]; ++k) {
                    dst[k] = in->sparks[k];
                    dst[k].size = in->sparks[k].size * px_scale;
                }
            }
            g->spark_buf.rev[f] = 1;
        }
    }
    /* per-instance spark UBO (age, lifetime, gravity) */
    for (uint32_t i = 0; i < ninst && i < WOOL_MAX_FX; ++i) {
        const FxInst* in = &inst[i];
        if (!g->spark_count[i]) continue;
        SparkUBO* sku = (SparkUBO*)g->spark_ubo_map[f][i];
        wool_cam_vp(cam, sku->vp);
        sku->time[0] = in->view.t;
        sku->time[1] = fx->sparks.lifetime;
        sku->time[2] = fx->sparks.gravity;
        sku->time[3] = 0.0f;
        sku->col[0] = fx->sparks.r; sku->col[1] = fx->sparks.g;
        sku->col[2] = fx->sparks.b; sku->col[3] = 1.0f;
        /* world-space screen-right/up PER PIXEL: U/|U|^2, V/|V|^2 */
        const float u2 = cam->ux * cam->ux + cam->uy * cam->uy + cam->uz * cam->uz;
        const float v2 = cam->vx * cam->vx + cam->vy * cam->vy + cam->vz * cam->vz;
        sku->camRight[0] = cam->ux / u2; sku->camRight[1] = cam->uy / u2;
        sku->camRight[2] = cam->uz / u2; sku->camRight[3] = 0.0f;
        sku->camUp[0] = cam->vx / v2; sku->camUp[1] = cam->vy / v2;
        sku->camUp[2] = cam->vz / v2; sku->camUp[3] = 0.0f;
    }

    /* smoke per instance: (re)create the density texture at the authored grid
     * size, upload when the tile revision moved, fill the smoke UBO.
     * smoke renders while the tile is alive — NOT gated on view.active, so the
     * post-lifetime fade-out still draws (the envelope alpha fades it to 0) */
    for (uint32_t i = 0; i < ninst && i < WOOL_MAX_FX; ++i) {
        const FxInst* in = &inst[i];
        g->smoke_on[i] = false;
        const SmokeTile* smoke = &in->smoke;
        if (in->smoke_inited && fx->smoke.enabled && in->smoke_alive && in->smoke_alpha > 0.0f) {
            if ((smoke->n != g->dens_n[i] || !g->dens_img[i]) && !pg_create_density(g, ctx, smoke->n, (int)i)) {
                /* creation failed — skip smoke this run */
            } else if (g->dens_img[i]) {
                pg_upload_density(g, ctx, smoke, f, (int)i);
                g->smoke_on[i] = true;
                SmokeUBO* mu = (SmokeUBO*)g->smoke_ubo_map[f][i];
                mu->camU[0] = cam->ux; mu->camU[1] = cam->uy; mu->camU[2] = cam->uz; mu->camU[3] = cam->ox;
                mu->camV[0] = cam->vx; mu->camV[1] = cam->vy; mu->camV[2] = cam->vz; mu->camV[3] = cam->oy;
                mu->camW[0] = cam->wx; mu->camW[1] = cam->wy; mu->camW[2] = cam->wz; mu->camW[3] = cam->zr;
                mu->boxMin[0] = smoke->bmin[0]; mu->boxMin[1] = smoke->bmin[1];
                mu->boxMin[2] = smoke->bmin[2]; mu->boxMin[3] = 3.0f;   /* sigma (extinction) */
                mu->boxMax[0] = smoke->bmax[0]; mu->boxMax[1] = smoke->bmax[1];
                mu->boxMax[2] = smoke->bmax[2]; mu->boxMax[3] = (float)fx->smoke.steps;
                mu->tint[0] = fx->smoke.r; mu->tint[1] = fx->smoke.g;
                mu->tint[2] = fx->smoke.b;
                mu->tint[3] = in->smoke_alpha;   /* envelope alpha */

                mu->params[0] = light->ambient; mu->params[1] = light->intensity;
                mu->params[2] = (float)g->w; mu->params[3] = (float)g->h;
                mu->sun[0] = light->dx; mu->sun[1] = light->dy; mu->sun[2] = light->dz;
                mu->sun[3] = light->intensity;
                for (int pi = 0; pi < WOOL_MAX_POINT_LIGHTS; ++pi) {
                    if (pi < (int)npoints) {
                        mu->points[pi][0] = points[pi].x; mu->points[pi][1] = points[pi].y;
                        mu->points[pi][2] = points[pi].z; mu->points[pi][3] = points[pi].intensity;
                        mu->pcols[pi][0] = points[pi].r; mu->pcols[pi][1] = points[pi].g;
                        mu->pcols[pi][2] = points[pi].b; mu->pcols[pi][3] = points[pi].radius;
                    } else {
                        memset(mu->points[pi], 0, sizeof mu->points[pi]);
                        memset(mu->pcols[pi], 0, sizeof mu->pcols[pi]);
                    }
                }
            }
        }
    }

    /* --- shadow pass (depth-only, sun) --- */
    VkClearValue sclear = { .depthStencil = { 1.0f, 0 } };
    VkRenderPassBeginInfo sb = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = g->shadow_pass, .framebuffer = g->shadow_fb,
        .renderArea = { { 0, 0 }, { g->shadow_size, g->shadow_size } },
        .clearValueCount = 1, .pClearValues = &sclear,
    };
    vkCmdBeginRenderPass(cmd, &sb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->shadow_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->shadow_layout,
                            0, 1, &g->sets[f], 0, nullptr);
    {
        const VkViewport svp = { 0, 0, (float)g->shadow_size, (float)g->shadow_size, 0, 1 };
        vkCmdSetViewport(cmd, 0, 1, &svp);
        vkCmdSetScissor(cmd, 0, 1, &(VkRect2D){ { 0, 0 }, { g->shadow_size, g->shadow_size } });
        const VkDeviceSize off = 0;
        if (world->vert_count && g->world.cap) {
            vkCmdBindVertexBuffers(cmd, 0, 1, &g->world.buf[f], &off);
            vkCmdDraw(cmd, world->vert_count, 1, 0, 0);
        }
        for (uint32_t i = 0; i < ninst && i < WOOL_MAX_FX; ++i) {
            const FxInst* in = &inst[i];
            if (!in->view.active) continue;
            if (effect_blast_radius_at(fx, &in->view) > 0.0f && in->blast_mesh.vert_count && g->blast[i].cap) {
                vkCmdBindVertexBuffers(cmd, 0, 1, &g->blast[i].buf[f], &off);
                vkCmdDraw(cmd, in->blast_mesh.vert_count, 1, 0, 0);
            }
        }
    }
    vkCmdEndRenderPass(cmd);

    /* --- mesh pass (offscreen MSAA) --- */
    VkClearValue clears[3] = {
        { .color = { { 0, 0, 0, 0 } } },
        { .color = { { 0, 0, 0, 0 } } },
        { .depthStencil = { 1.0f, 0 } },
    };
    VkRenderPassBeginInfo mb = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = g->mesh_pass, .framebuffer = g->mesh_fb,
        .renderArea = { { 0, 0 }, { g->w, g->h } },
        .clearValueCount = 3, .pClearValues = clears,
    };
    vkCmdBeginRenderPass(cmd, &mb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->mesh_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->mesh_layout,
                            0, 1, &g->sets[f], 0, nullptr);
    {
        const VkViewport mvp = { 0, (float)g->h, (float)g->w, -(float)g->h, 0, 1 };  /* Y-flip, same as backend */
        vkCmdSetViewport(cmd, 0, 1, &mvp);
        vkCmdSetScissor(cmd, 0, 1, &(VkRect2D){ { 0, 0 }, { g->w, g->h } });
        const VkDeviceSize off = 0;
        const float pc0[4] = { 0, 0, 0, 0 };
        if (world->vert_count && g->world.cap) {
            vkCmdPushConstants(cmd, g->mesh_layout,
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                               0, sizeof pc0, pc0);
            vkCmdBindVertexBuffers(cmd, 0, 1, &g->world.buf[f], &off);
            vkCmdDraw(cmd, world->vert_count, 1, 0, 0);
        }
    }
    /* sparks (emissive billboards, depth-tested, no depth write) — one instanced
     * draw per playing instance, BEFORE the blast so the fireball stays on top */
    if (g->spark_buf.cap) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->spark_pipeline);
        const VkDeviceSize offs[2] = { 0, 0 };
        VkBuffer bufs[2] = { g->spark_buf.buf[f], g->quad_buf };
        vkCmdBindVertexBuffers(cmd, 0, 2, bufs, offs);
        for (uint32_t i = 0; i < ninst && i < WOOL_MAX_FX; ++i) {
            if (!g->spark_count[i]) continue;
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->spark_layout,
                                    0, 1, &g->spark_sets[f][i], 0, nullptr);
            vkCmdDraw(cmd, 6, g->spark_count[i], 0, g->spark_base[i]);
        }
    }
    /* blast LAST in the mesh pass: the fireball renders over the sparks */
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->mesh_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->mesh_layout,
                            0, 1, &g->sets[f], 0, nullptr);
    {
        for (uint32_t i = 0; i < ninst && i < WOOL_MAX_FX; ++i) {
            const FxInst* in = &inst[i];
            if (!in->view.active) continue;
            if (effect_blast_radius_at(fx, &in->view) > 0.0f && in->blast_mesh.vert_count && g->blast[i].cap) {
                const float pc0[4] = { 0, 0, 0, 0 };
                vkCmdPushConstants(cmd, g->mesh_layout,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof pc0, pc0);
                const VkDeviceSize off = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &g->blast[i].buf[f], &off);
                vkCmdDraw(cmd, in->blast_mesh.vert_count, 1, 0, 0);
            }
        }
    }
    vkCmdEndRenderPass(cmd);

    /* resolve -> shader read (overlay samples it); depth -> shader read (smoke fades against it) */
    {
        VkImageMemoryBarrier bars[2] = {
            { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
              .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
              .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
              .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
              .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
              .image = g->resolve_img,
              .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } },
            { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
              .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
              .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
              .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
              .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
              .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
              .image = g->depth_img,
              .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 } },
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                  VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                             0, nullptr, 0, nullptr, 2, bars);
    }
}

/** @brief Draw the preview inside the backend render pass: the overlay
 *         composite (resolved mesh image, SN-clipped to the viewport node),
 *         then the smoke raymarch on top (same clip, premultiplied). */
static inline void preview_gpu_draw(PreviewGpu* g, RendererContext* ctx, uint32_t vp_node) {
    if (!g->ok) return;
    VkCommandBuffer cmd = ctx->command_buffers[ctx->current_frame];
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->overlay_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->overlay_layout,
                            0, 1, &g->overlay_set, 0, nullptr);
    const float pc[4] = { (float)vp_node, getenv("WOOL_NOSNCLIP") ? 1.0f : 0.0f, 0, 0 };
    vkCmdPushConstants(cmd, g->overlay_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
    const VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &ctx->quad_vbo, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);

    /* one fullscreen smoke raymarch per live instance, composited in order */
    for (int i = 0; i < WOOL_MAX_FX; ++i) {
        if (!g->smoke_on[i] || !g->dens_img[i]) continue;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->smoke_pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->smoke_layout,
                                0, 1, &g->smoke_sets[ctx->current_frame][i], 0, nullptr);
        vkCmdPushConstants(cmd, g->smoke_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
        vkCmdDraw(cmd, 3, 1, 0, 0);   /* fullscreen triangle, no vertex buffer */
    }
}

#endif /* WOOL_RENDERER_VULKAN */
