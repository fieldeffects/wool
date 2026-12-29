/**
 * @file utility/make_prop.c
 * @brief Author wool's demo voxel prop (assets/prop/crystal.manifold) from a
 *        fixed seed — a small "crystal" blob — and self-validate the written
 *        asset with the manifold library before exiting 0.
 *
 * Usage: make_prop [out.manifold]     (default: assets/prop/crystal.manifold)
 */
#include "../src/wfield.h"   /* wool_manifold_write, wf_vnoise3d, wf_mkdir */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* validate the written folder asset with the manifold lib (mirrors
 * utility/png2manifold.c in loom): parse manifest, validate, decode every
 * layer and compare against the source voxels */
static ManifoldStatus mp_load_layer(void* ctx, const ManifoldNode* layer,
                                   const unsigned char** data, size_t* len,
                                   char* err, size_t errlen) {
    return wf_mf_load_layer(ctx, layer, data, len, err, errlen);
}

static int validate_output(const char* dir, uint32_t W, uint32_t H, uint32_t D,
                           const uint8_t* vox) {
    char mp[1024];
    snprintf(mp, sizeof mp, "%s/manifest.scm", dir);
    ManifoldDoc doc = manifoldscm_parse_file(mp);
    if (!doc.root) {
        fprintf(stderr, "make_prop: manifest parse failed: %s\n", doc.error ? doc.error : "?");
        free(doc.error);
        return 1;
    }
    ManifoldSource src;
    memset(&src, 0, sizeof src);
    src.load_layer = mp_load_layer;
    src.ctx = (void*)dir;
    ManifoldIssue issues[64];
    const size_t ni = manifold_validate(doc.root, &src, issues, 64);
    size_t fatal = 0;
    for (size_t i = 0; i < ni; ++i) {
        if (strncmp(issues[i].msg, "duplicate key", 13) == 0) continue;  /* spec-legal layer list */
        fprintf(stderr, "make_prop: validate: %s (line %zu)\n", issues[i].msg, issues[i].line);
        ++fatal;
    }
    /* decode each layer and compare with the source occupancy */
    const ManifoldNode** layers = nullptr;
    const size_t nlayers = manifold_collect_layers(doc.root, &layers);
    for (size_t li = 0; li < nlayers; ++li) {
        const ManifoldNode* L = layers[li];
        int64_t s = 0, a = 0, b = 0, w = 0, h = 0;
        if (!manifold_get_int(L, "z", &s) || !manifold_get_int(L, "x", &a) ||
            !manifold_get_int(L, "y", &b) || !manifold_get_int(L, "w", &w) ||
            !manifold_get_int(L, "h", &h)) {
            fprintf(stderr, "make_prop: bad layer keys\n");
            ++fatal;
            continue;
        }
        const unsigned char* data = nullptr;
        size_t len = 0;
        char err[256];
        if (mp_load_layer((void*)dir, L, &data, &len, err, sizeof err) != MANIFOLD_OK) {
            fprintf(stderr, "make_prop: layer read: %s\n", err);
            ++fatal;
            continue;
        }
        ManifoldImage img;
        size_t consumed = 0;
        if (manifold_image_decode(data, len, &img, &consumed, err, sizeof err) != MANIFOLD_OK) {
            fprintf(stderr, "make_prop: layer decode: %s\n", err);
            ++fatal;
            free((void*)data);
            continue;
        }
        for (int64_t py = 0; py < h; ++py)
            for (int64_t px = 0; px < w; ++px) {
                const unsigned char* p = img.pixels + ((size_t)py * img.width + (size_t)px) * 4;
                const uint8_t src_v = vox[((size_t)s * H + (uint32_t)(b + py)) * W + (uint32_t)(a + px)];
                const uint8_t want = src_v ? 255 : 0;
                if (p[3] != want || (want && p[0] != src_v)) {
                    fprintf(stderr, "make_prop: pixel mismatch at layer %lld (%lld,%lld): A=%u want %u\n",
                            (long long)s, (long long)px, (long long)py, p[3], want);
                    ++fatal;
                }
            }
        manifold_image_free(&img);
        free((void*)data);
    }
    free((void*)layers);
    manifold_doc_free(doc);
    if (fatal) return 1;
    printf("make_prop: %s validated OK (%zu layers, %ux%ux%u)\n", dir, nlayers, W, H, D);
    return 0;
}

int main(int argc, char** argv) {
    const char* out = argc > 1 ? argv[1] : "assets/prop/crystal.manifold";
    const uint32_t W = 24, H = 24, D = 20;
    uint8_t* vox = (uint8_t*)calloc((size_t)W * H * D, 1);
    if (!vox) return 2;
    /* authored crystal: an elongated octahedron with seeded lumps and a
     * amber tip (material 4), deterministic from the fixed seed 20260101 */
    const uint32_t seed = 20260101u;
    for (uint32_t z = 0; z < D; ++z)
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                const float dx = (float)x - (W - 1) * 0.5f;
                const float dy = (float)y - (H - 1) * 0.5f;
                const float dz = (float)z - (D - 1) * 0.45f;
                const float r = sqrtf(dx * dx * 1.4f + dy * dy * 1.4f + dz * dz * 0.55f);
                const float lump = wf_vnoise3d(seed, (float)x * 0.35f, (float)y * 0.35f, (float)z * 0.35f);
                if (r < 8.0f + lump * 2.5f)
                    vox[((size_t)z * H + y) * W + x] = (z > D - 5) ? 4 : 3;
            }
    if (!wool_manifold_write(out, "crystal", W, H, D, vox)) {
        fprintf(stderr, "make_prop: write failed: %s\n", out);
        free(vox);
        return 1;
    }
    const int rc = validate_output(out, W, H, D, vox);
    free(vox);
    return rc;
}
