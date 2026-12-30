#|
 | src/tuning.scm — wool's tuning table (s7 content plane, inherited loom rule
 | AGENTS.md §3.2/§7: Scheme defines WHAT the numbers are; the C host reads
 | them back through s7_name_to_value after loading).
 |
 | The host reads: wool-sun (light direction, normalised), wool-ambient,
 | wool-sun-intensity, the wool-materials table (id, r, g, b, roughness,
 | metallic, emissive) that feeds the GPU material uniform and the software
 | palette, the preview scene parameters (wool-scene-*: size, seed, terrain
 | feature/max height) and the default effect table file.
 |#

;; Directional light: unit vector TOWARD the light (same default as loom).
(define wool-sun (list 0.45 -0.30 0.84))

;; Ambient and sun intensity (Lambert term scale).
(define wool-ambient 0.30)
(define wool-sun-intensity 1.0)

;; The scene's static point light (slot 0); the effect's light layer uses
;; slot 1. Unshadowed, distance-attenuated Lambert — loom's point-light model.
(define wool-point (list 0.0 0.0 30.0 0.55 0.75 1.0 0.6))

;; Preview scene: a small generated test scene — a flat terrain block from
;; loom-style fractal value noise (deterministic seed), switchable on/off.
(define wool-scene-size-x 96)     ; terrain footprint in cells
(define wool-scene-size-y 96)
(define wool-scene-size-z 32)     ; grid z extent
(define wool-scene-maxh 14)      ; max terrain height (cells)
(define wool-scene-feature 18)   ; noise feature size (cells)
(define wool-scene-seed 20260101)
(define wool-scene-rocks 0)     ; rock blobs on the terrain — 0 = plain uniform block
(define wool-terrain-on 0)   ; terrain block on/off — OFF by default; the SCENE
                             ; panel's TERRAIN checkbox mirrors this at startup
(define wool-retrig 1)      ; RETRIGGER — ON: a new TRIGGER/LMB replaces the
                             ; playing effect; OFF: a new one is added on top

;; Default effect table (save/load target directory is <exe>/effects/).
;; "mushroom_ns" is the bundled v2 preset (assets/effects/mushroom_ns.scm,
;; copied next to the binary at build time and seeded into <exe>/effects/
;; on first run when no user-saved file exists there). WOOL_EFFECT=<name>
;; or WOOL_LOAD=<path> override this at startup.
(define wool-effect-name "mushroom_ns")

;; Material table: (id red green blue roughness metallic emissive).
;; roughness 0 = mirror-sharp specular, 1 = diffuse-only.
;; Id 7 is wool's EMISSIVE slot: the blast core renders through the regular
;; mesh path with emissive strength 1 (unlit); this is wool's answer to the
;; open decision "emissive material representation in loom's PBR-lite table" —
;; an extra emissive term in the material uniform, albedo added unlit.
(define wool-materials
  (list
    (list 1 0.55 0.56 0.58 0.90 0.0 0.0)   ; terrain — uniform grey
    (list 2 0.45 0.60 0.38 0.85 0.0 0.0)   ; grass
    (list 3 0.51 0.67 1.00 0.45 0.1 0.0)   ; wet stone
    (list 4 1.00 0.80 0.42 0.60 0.0 0.0)   ; amber
    (list 5 0.97 0.55 0.42 0.50 0.0 0.0)   ; coral
    (list 6 0.51 1.00 0.85 0.35 0.6 0.0)   ; chrome mint
    (list 7 1.00 0.85 0.55 0.40 0.0 1.0)   ; EMISSIVE (blast core)
  ))

;; Smoke noise volume (exported as a .plane stack; generated from this seed
;; when the asset is missing).
(define wool-noise-seed 4242)
(define wool-noise-res 64)
(define wool-noise-path "assets/noise3d")   ; relative to the exe dir
