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
        (perturb 0.28)         ; injection noise amplitude (RT seeding)
        (perturb-seed 20260207)
        (turb 0.25)            ; per-step curl-of-noise stir (breaks late-phase symmetry)
        (erode 0.12)           ; noise-shaped density erosion (late-phase filaments)
        (wind 0.6 0.3 0)))     ; ambient wind (world units/s)
