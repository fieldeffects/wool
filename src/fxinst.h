/* fxinst.h — one live effect INSTANCE (there may be several at once when the
 * RETRIGGER toggle is off: each LMB/TRIGGER adds a new explosion instead of
 * replacing the playing one).
 *
 * C owns the per-instance state; s7 only owns the authored Effect (ed->fx)
 * and the RETRIGGER toggle. Included by wool.h and preview_gpu.h. */
#ifndef WOOL_FXINST_H
#define WOOL_FXINST_H

#include "effect.h"   /* Effect, EffectPlay, WSpark */
#include "smoke.h"    /* SmokeTile */
#include "wmesh.h"    /* WMesh */

#define WOOL_MAX_FX 4   /* simultaneous explosions cap (smoke tiles are ~11MB each at 64^3) */

typedef struct {
    EffectPlay view;        /* view.t = this instance's AGE (s since its trigger) */
    float      t0;          /* global timeline (Wool.play.t) at which it was triggered */
    SmokeTile  smoke;
    bool       smoke_inited;
    bool       smoke_alive; /* density above fade threshold: render + keep stepping */
    float      smoke_alpha; /* envelope opacity for this instance */
    WMesh      blast_mesh;
    float      blast_t_built;
    uint64_t   blast_gen_built;
    WSpark*    sparks;
    uint32_t   spark_cap;
} FxInst;

static inline void fxinst_free(FxInst* in) {
    if (in->smoke_inited) smoke_free(&in->smoke);
    in->smoke_inited = false;
    wmesh_free(&in->blast_mesh);
    free(in->sparks);
    in->sparks = nullptr;
    in->spark_cap = 0;
    in->view.active = false;
}

#endif
