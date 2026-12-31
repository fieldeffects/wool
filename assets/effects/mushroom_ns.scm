;; mushroom_ns — wool's DEFAULT preset (loaded at startup when no WOOL_LOAD /
;; WOOL_EFFECT is given and no user-saved <exe>/effects/mushroom_ns.scm exists;
;; the bundled copy here is seeded into <exe>/effects/ on first run).
;;
;; A v2 showcase: full Navier-Stokes smoke in mushroom mode — a hot
;; compact burst (the cap) plus a short sustained stem, terrain coupling ON
;; (smoke splits around the crystal prop / pools in craters), a hot->cool
;; temperature tint, and RT-seeding perturbation. All v2 keys are optional
;; (version stays 1); this file spells them out explicitly.
((version 1)
 (name "mushroom_ns")
 (light (enabled 1) (lifetime 1.8) (color 1 0.6 0.25)
        (intensity ((0 14) (0.2 6) (1 0))) (radius 14) (offset 0 0 2))
 (smoke (enabled 1) (lifetime 5)
        (emission ((0 1) (0.25 0.9) (0.6 0.5) (1 0)))
        (buoyancy 3) (dissipation 0.15) (expansion 1.2) (scale 1)
        (grid 64) (steps 40) (seed 4242) (color 0.32 0.3 0.33)
        ;; --- v2 solver keys ---
        (iterations 60)        ; Jacobi pressure iterations (residual < 1e-3 pinned at 60)
        (vorticity 0.2)        ; confinement strength (restores small swirls)
        (temperature 1.25)    ; temperature scale driving buoyancy
        (hot 1 0.75 0.45)      ; hot tint; the renderer lerps cool (color) -> hot by temp
        (obstacles 1)          ; terrain coupling on/off
        (mode mushroom)       ; burst | plume | mushroom (RT vortex-ring cap + stem)
        (perturb 0)            ; injection noise amplitude (RT seeding) — neutral = 0
        (perturb-seed 20260207)
        (turb 0)               ; per-step curl-of-noise stir — neutral = 0 (off)
        (erode 0)              ; noise-shaped density erosion — neutral = 0 (off)
        (wind 0 0 0)           ; ambient wind (world units/s) — neutral = 0
        ;; --- v3 tuning keys (all optional; NEUTRAL defaults = the C defaults,
        ;; i.e. each modifier off or identity, so a fresh effect is plain) ---
        (drag 0)               ; linear velocity damping 1/s — neutral = 0 (off)
        (cool 0)               ; extra temp relaxation 1/s — neutral = 0 (off)
        (strat 0.8)            ; ambient temperature at the tile TOP (bottom = 0)
        (throw 8)              ; emission outward speed (world units/s)
        (stick 0)              ; wall tangential damping 0..1 — neutral = 0 (free-slip)
        (tscale 4)             ; turbulence wavelength in cells — neutral = 4
        (absorb 1)             ; raymarch extinction multiplier — neutral = 1
        (scatter 0)))          ; Henyey-Greenstein g on the sun term — neutral = 0
