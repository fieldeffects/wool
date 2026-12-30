#|
 | src/fxsmoke.scm — the SMOKE layer group: the volumetric layer (sanctioned
 | effects-overlay carve-out, see AGENTS.md). Row map: 0 group label, 1 EN, 2
 | LIFE, 3..5 EMISSION curve, 6 BUOY, 7 DISS, 8 EXPAND, 9 SIZE, 10 GRID, 11
 | STEPS, 12 SEED, 13..15 R/G/B.
 | GRID/STEPS/SIZE are amounts (resolution, step count, cloud scale) -> ribbon.
 |#
(define smoke-id       (encode-uid mt-smoke 0 pt-node 0))
(define sm-title-uid   (encode-uid mt-smoke 0 pt-text 1))
(define sm-en-uid      (encode-uid mt-smoke 0 pt-control 1))
(define sm-en-label-uid (encode-uid mt-smoke 0 pt-text 2))
(define sm-life-uid (encode-uid mt-smoke 0 pt-control 2))
(define sm-life-label-uid (encode-uid mt-smoke 0 pt-text 3))
(define sm-emi-curve-uid (encode-uid mt-smoke 0 pt-control 3))  ; EMISSION curve
(define sm-emi-label-uid (encode-uid mt-smoke 0 pt-text 4))
(define sm-buoy-uid (encode-uid mt-smoke 0 pt-control 4))
(define sm-buoy-label-uid (encode-uid mt-smoke 0 pt-text 5))
(define sm-diss-uid (encode-uid mt-smoke 0 pt-control 5))
(define sm-diss-label-uid (encode-uid mt-smoke 0 pt-text 6))
(define sm-exp-uid (encode-uid mt-smoke 0 pt-control 6))
(define sm-exp-label-uid (encode-uid mt-smoke 0 pt-text 7))
(define sm-grid-uid (encode-uid mt-smoke 0 pt-control 7))
(define sm-grid-label-uid (encode-uid mt-smoke 0 pt-text 8))
(define sm-steps-uid (encode-uid mt-smoke 0 pt-control 8))
(define sm-steps-label-uid (encode-uid mt-smoke 0 pt-text 9))
(define sm-seed-uid (encode-uid mt-smoke 0 pt-control 9))
(define sm-seed-label-uid (encode-uid mt-smoke 0 pt-text 10))
(define sm-r-uid (encode-uid mt-smoke 0 pt-control 10))
(define sm-g-uid (encode-uid mt-smoke 0 pt-control 11))
(define sm-b-uid (encode-uid mt-smoke 0 pt-control 12))
(define sm-r-label-uid (encode-uid mt-smoke 0 pt-text 11))
(define sm-g-label-uid (encode-uid mt-smoke 0 pt-text 12))
(define sm-b-label-uid (encode-uid mt-smoke 0 pt-text 13))
(define sm-scale-uid (encode-uid mt-smoke 0 pt-control 13))
(define sm-scale-label-uid (encode-uid mt-smoke 0 pt-text 14))

(define smoke-width  (+ ui-pad ui-label-w ui-gap ui-slider-w ui-gap ui-val-w ui-pad))
(define smoke-height (+ (ui-row 16) ui-row-h ui-pad))
(define smoke-anchors ANCHOR_NONE)

(define (smoke-descriptor)
  (apply append
    (list
      (list (sector ID: smoke-id Width: smoke-width Height: smoke-height
                    Type: ST_NODE Label: "SMOKE" Flags: 0))
      (list (ui-group-label smoke-id sm-title-uid "SMOKE" (ui-row 0)))
      (ui-toggle-label smoke-id sm-en-uid sm-en-label-uid "EN" ui-pad (ui-row 1) 1)
      (ui-label-slider smoke-id sm-life-label-uid sm-life-uid "LIFE" (ui-row 2)
                       ui-slider-w 3.0 0.5 12 0.1 0.01)
      (list (ui-text smoke-id sm-emi-label-uid "EMI" ui-pad (ui-row 3) ui-label-w))
      (ui-curve smoke-id sm-emi-curve-uid (ui-row 3))
      (ui-label-slider smoke-id sm-buoy-label-uid sm-buoy-uid "BUOY" (ui-row 6)
                       ui-slider-w 2.2 0 10 0.1 0.02)
      (ui-label-slider smoke-id sm-diss-label-uid sm-diss-uid "DISS" (ui-row 7)
                       ui-slider-w 0.35 0 2 0.05 0.01)
      (ui-label-slider smoke-id sm-exp-label-uid sm-exp-uid "EXPAND" (ui-row 8)
                       ui-slider-w 0.5 0 2 0.1 0.02)
      ;; SIZE is an amount (whole-cloud scale) -> ribbon
      (ui-ribbon-label-slider smoke-id sm-scale-label-uid sm-scale-uid "SIZE" (ui-row 9)
                       ui-slider-w 1.0 0.25 4 0.25 0.01)
      ;; GRID (density resolution) and STEPS (raymarch steps) are amounts -> ribbon
      (ui-ribbon-label-slider smoke-id sm-grid-label-uid sm-grid-uid "GRID" (ui-row 10)
                       ui-slider-w 64 32 96 16 0)
      (ui-ribbon-label-slider smoke-id sm-steps-label-uid sm-steps-uid "STEPS" (ui-row 11)
                       ui-slider-w 32 8 64 8 0)
      (ui-label-slider smoke-id sm-seed-label-uid sm-seed-uid "SEED" (ui-row 12)
                       ui-slider-w 4242 1 9999999 1 0)
      (ui-label-slider smoke-id sm-r-label-uid sm-r-uid "R" (ui-row 13)
                       ui-slider-w 0.25 0 1 0.05 0.01)
      (ui-label-slider smoke-id sm-g-label-uid sm-g-uid "G" (ui-row 14)
                       ui-slider-w 0.24 0 1 0.05 0.01)
      (ui-label-slider smoke-id sm-b-label-uid sm-b-uid "B" (ui-row 15)
                       ui-slider-w 0.26 0 1 0.05 0.01))))
