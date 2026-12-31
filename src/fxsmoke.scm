#|
 | src/fxsmoke.scm — the SMOKE layer group: the volumetric layer (sanctioned
 | effects-overlay carve-out, see AGENTS.md). Row map: 0 group label, 1 EN, 2
 | LIFE, 3..5 EMISSION curve, 6 BUOY, 7 DISS, 8 EXPAND, 9 SIZE, 10 GRID, 11
 | STEPS, 12 SEED, 13..15 R/G/B, then the NS solver block: 16 ITER, 17 VORT,
 | 18 TEMP, 19 OBST, 20 MODE, 21 PERT, 22 PSEED, 23 HOTEN, 24..26 HOT R/G/B,
 | 27 TURB, 28 ERODE, 29..31 WIND X/Y/Z.
 | GRID/STEPS/SIZE/ITER are amounts (resolution, step count, cloud scale,
 | iteration count) -> ribbon sliders; MODE is an index -> ribbon;
 | the rest tune -> grip.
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
;; NS solver block (additive; schema keys are optional, defaults in C)
(define sm-iter-uid     (encode-uid mt-smoke 0 pt-control 15))  ; Jacobi iterations
(define sm-iter-label-uid (encode-uid mt-smoke 0 pt-text 16))
(define sm-vort-uid     (encode-uid mt-smoke 0 pt-control 16))  ; confinement eps
(define sm-vort-label-uid (encode-uid mt-smoke 0 pt-text 17))
(define sm-temp-uid     (encode-uid mt-smoke 0 pt-control 17))  ; temperature scale
(define sm-temp-label-uid (encode-uid mt-smoke 0 pt-text 18))
(define sm-obst-uid     (encode-uid mt-smoke 0 pt-control 18))  ; terrain coupling on/off
(define sm-obst-label-uid (encode-uid mt-smoke 0 pt-text 19))
(define sm-mode-uid     (encode-uid mt-smoke 0 pt-control 19))  ; 0 burst 1 plume 2 mushroom
(define sm-mode-label-uid (encode-uid mt-smoke 0 pt-text 20))
(define sm-pert-uid     (encode-uid mt-smoke 0 pt-control 20))  ; injection noise amp
(define sm-pert-label-uid (encode-uid mt-smoke 0 pt-text 21))
(define sm-pseed-uid    (encode-uid mt-smoke 0 pt-control 21))  ; perturb seed
(define sm-pseed-label-uid (encode-uid mt-smoke 0 pt-text 22))
(define sm-hoten-uid    (encode-uid mt-smoke 0 pt-control 22))  ; hot tint on/off
(define sm-hoten-label-uid (encode-uid mt-smoke 0 pt-text 23))
(define sm-hotr-uid     (encode-uid mt-smoke 0 pt-control 23))
(define sm-hotg-uid     (encode-uid mt-smoke 0 pt-control 24))
(define sm-hotb-uid     (encode-uid mt-smoke 0 pt-control 25))
(define sm-hotr-label-uid (encode-uid mt-smoke 0 pt-text 24))
(define sm-hotg-label-uid (encode-uid mt-smoke 0 pt-text 25))
(define sm-hotb-label-uid (encode-uid mt-smoke 0 pt-text 26))
;; turbulence / erosion / wind (per-step forces — break the late-phase symmetry)
(define sm-turb-uid   (encode-uid mt-smoke 0 pt-control 26))
(define sm-turb-label-uid (encode-uid mt-smoke 0 pt-text 27))
(define sm-erode-uid  (encode-uid mt-smoke 0 pt-control 27))
(define sm-erode-label-uid (encode-uid mt-smoke 0 pt-text 28))
(define sm-wx-uid     (encode-uid mt-smoke 0 pt-control 28))
(define sm-wx-label-uid (encode-uid mt-smoke 0 pt-text 29))
(define sm-wy-uid     (encode-uid mt-smoke 0 pt-control 29))
(define sm-wy-label-uid (encode-uid mt-smoke 0 pt-text 30))
(define sm-wz-uid     (encode-uid mt-smoke 0 pt-control 30))
(define sm-wz-label-uid (encode-uid mt-smoke 0 pt-text 31))

(define smoke-width  (+ ui-pad ui-label-w ui-gap ui-slider-w ui-gap ui-val-w ui-pad))
(define smoke-height (+ (ui-row 32) ui-row-h ui-pad))
(define smoke-anchors ANCHOR_NONE)

(define (smoke-descriptor)
  (apply append
    (list
      (list (sector ID: smoke-id Width: smoke-width Height: smoke-height
                    Type: ST_NODE Label: "SMOKE" Flags: 0))
      (list (ui-group-label smoke-id sm-title-uid "SMOKE" (ui-row 0)))
      (ui-toggle-label smoke-id sm-en-uid sm-en-label-uid "EN" ui-pad (ui-row 1) 1)
      (ui-label-slider smoke-id sm-life-label-uid sm-life-uid "LIFE" (ui-row 2)
                       ui-slider-w 3.0 0.5 30 0.5 0.05)
      (list (ui-text smoke-id sm-emi-label-uid "EMI" ui-pad (ui-row 3) ui-label-w))
      (ui-curve smoke-id sm-emi-curve-uid (ui-row 3))
      (ui-label-slider smoke-id sm-buoy-label-uid sm-buoy-uid "BUOY" (ui-row 6)
                       ui-slider-w 2.2 0 40 0.2 0.05)
      (ui-label-slider smoke-id sm-diss-label-uid sm-diss-uid "DISS" (ui-row 7)
                       ui-slider-w 0.35 0 8 0.05 0.02)
      (ui-label-slider smoke-id sm-exp-label-uid sm-exp-uid "EXPAND" (ui-row 8)
                       ui-slider-w 0.5 0 8 0.1 0.05)
      ;; SIZE is an amount (whole-cloud scale) -> ribbon
      (ui-ribbon-label-slider smoke-id sm-scale-label-uid sm-scale-uid "SIZE" (ui-row 9)
                       ui-slider-w 1.0 0.25 8 0.25 0.05)
      ;; GRID (density resolution) and STEPS (raymarch steps) are amounts -> ribbon
      (ui-ribbon-label-slider smoke-id sm-grid-label-uid sm-grid-uid "GRID" (ui-row 10)
                       ui-slider-w 64 32 96 16 0)
      (ui-ribbon-label-slider smoke-id sm-steps-label-uid sm-steps-uid "STEPS" (ui-row 11)
                       ui-slider-w 32 8 64 8 0)
      (ui-label-slider smoke-id sm-seed-label-uid sm-seed-uid "SEED" (ui-row 12)
                       ui-slider-w 4242 1 99999999 1 0)
      (ui-label-slider smoke-id sm-r-label-uid sm-r-uid "R" (ui-row 13)
                       ui-slider-w 0.25 0 1 0.05 0.01)
      (ui-label-slider smoke-id sm-g-label-uid sm-g-uid "G" (ui-row 14)
                       ui-slider-w 0.24 0 1 0.05 0.01)
      (ui-label-slider smoke-id sm-b-label-uid sm-b-uid "B" (ui-row 15)
                       ui-slider-w 0.26 0 1 0.05 0.01)
      ;; --- NS solver block ---
      ;; MODE (0 burst, 1 plume, 2 mushroom) is an index -> ribbon; ITER is
      ;; an amount -> ribbon; the rest tune -> grip
      (ui-ribbon-label-slider smoke-id sm-iter-label-uid sm-iter-uid "ITER" (ui-row 16)
                       ui-slider-w 60 8 256 4 0)
      (ui-label-slider smoke-id sm-vort-label-uid sm-vort-uid "VORT" (ui-row 17)
                       ui-slider-w 0.15 0 8 0.05 0.02)
      (ui-label-slider smoke-id sm-temp-label-uid sm-temp-uid "TEMP" (ui-row 18)
                       ui-slider-w 1.0 0 16 0.25 0.05)
      (ui-toggle-label smoke-id sm-obst-uid sm-obst-label-uid "OBST" ui-pad (ui-row 19) 1)
      (ui-ribbon-label-slider smoke-id sm-mode-label-uid sm-mode-uid "MODE" (ui-row 20)
                       ui-slider-w 0 0 2 1 0)
      (ui-label-slider smoke-id sm-pert-label-uid sm-pert-uid "PERT" (ui-row 21)
                       ui-slider-w 0.2 0 4 0.05 0.02)
      (ui-label-slider smoke-id sm-pseed-label-uid sm-pseed-uid "PSEED" (ui-row 22)
                       ui-slider-w 20260130 1 99999999 1 0)
      (ui-toggle-label smoke-id sm-hoten-uid sm-hoten-label-uid "HOT" ui-pad (ui-row 23) 0)
      (ui-label-slider smoke-id sm-hotr-label-uid sm-hotr-uid "HOTR" (ui-row 24)
                       ui-slider-w 1.0 0 1 0.05 0.01)
      (ui-label-slider smoke-id sm-hotg-label-uid sm-hotg-uid "HOTG" (ui-row 25)
                       ui-slider-w 0.9 0 1 0.05 0.01)
      (ui-label-slider smoke-id sm-hotb-label-uid sm-hotb-uid "HOTB" (ui-row 26)
                       ui-slider-w 0.8 0 1 0.05 0.01)
      ;; TURB/ERODE/WIND tune the per-step forces -> grip sliders
      (ui-label-slider smoke-id sm-turb-label-uid sm-turb-uid "TURB" (ui-row 27)
                       ui-slider-w 0 0 8 0.05 0.02)
      (ui-label-slider smoke-id sm-erode-label-uid sm-erode-uid "ERODE" (ui-row 28)
                       ui-slider-w 0 0 4 0.05 0.02)
      (ui-label-slider smoke-id sm-wx-label-uid sm-wx-uid "WX" (ui-row 29)
                       ui-slider-w 0 -32 32 0.5 0.1)
      (ui-label-slider smoke-id sm-wy-label-uid sm-wy-uid "WY" (ui-row 30)
                       ui-slider-w 0 -32 32 0.5 0.1)
      (ui-label-slider smoke-id sm-wz-label-uid sm-wz-uid "WZ" (ui-row 31)
                       ui-slider-w 0 -32 32 0.5 0.1))))
