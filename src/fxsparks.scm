#|
 | src/fxsparks.scm — the SPARKS layer group: GPU-analytic particles (spawn
 | state seeded from the blast noise seed; p += v*t, v.z -= g*t^2 in the
 | shader). Row map: 0 group label, 1 EN, 2 COUNT, 3 LIFE, 4..6 SPEED curve,
 | 7 GRAV, 8 SIZE, 9 SEED, 10..12 R/G/B.
 |#
(define sparks-id       (encode-uid mt-sparks 0 pt-node 0))
(define sp-title-uid   (encode-uid mt-sparks 0 pt-text 1))
(define sp-en-uid      (encode-uid mt-sparks 0 pt-control 1))
(define sp-en-label-uid (encode-uid mt-sparks 0 pt-text 2))
(define sp-count-uid (encode-uid mt-sparks 0 pt-control 2))
(define sp-count-label-uid (encode-uid mt-sparks 0 pt-text 3))
(define sp-life-uid (encode-uid mt-sparks 0 pt-control 3))
(define sp-life-label-uid (encode-uid mt-sparks 0 pt-text 4))
(define sp-spd-curve-uid (encode-uid mt-sparks 0 pt-control 4))  ; SPEED curve
(define sp-spd-label-uid (encode-uid mt-sparks 0 pt-text 5))
(define sp-grav-uid (encode-uid mt-sparks 0 pt-control 5))
(define sp-grav-label-uid (encode-uid mt-sparks 0 pt-text 6))
(define sp-size-uid (encode-uid mt-sparks 0 pt-control 6))
(define sp-size-label-uid (encode-uid mt-sparks 0 pt-text 7))
(define sp-seed-uid (encode-uid mt-sparks 0 pt-control 7))
(define sp-seed-label-uid (encode-uid mt-sparks 0 pt-text 8))
(define sp-r-uid (encode-uid mt-sparks 0 pt-control 8))
(define sp-g-uid (encode-uid mt-sparks 0 pt-control 9))
(define sp-b-uid (encode-uid mt-sparks 0 pt-control 10))
(define sp-r-label-uid (encode-uid mt-sparks 0 pt-text 9))
(define sp-g-label-uid (encode-uid mt-sparks 0 pt-text 10))
(define sp-b-label-uid (encode-uid mt-sparks 0 pt-text 11))

(define sparks-width  (+ ui-pad ui-label-w ui-gap ui-slider-w ui-gap ui-val-w ui-pad))
(define sparks-height (+ (ui-row 13) ui-row-h ui-pad))
(define sparks-anchors ANCHOR_NONE)

(define (sparks-descriptor)
  (apply append
    (list
      (list (sector ID: sparks-id Width: sparks-width Height: sparks-height
                    Type: ST_NODE Label: "SPARKS" Flags: 0))
      (list (ui-group-label sparks-id sp-title-uid "SPARKS" (ui-row 0)))
      (ui-toggle-label sparks-id sp-en-uid sp-en-label-uid "EN" ui-pad (ui-row 1) 1)
      ;; COUNT is an amount -> ribbon
      (ui-ribbon-label-slider sparks-id sp-count-label-uid sp-count-uid "COUNT" (ui-row 2)
                       ui-slider-w 220 0 2000 10 1)
      (ui-label-slider sparks-id sp-life-label-uid sp-life-uid "LIFE" (ui-row 3)
                       ui-slider-w 1.5 0.1 8 0.1 0.01)
      (list (ui-text sparks-id sp-spd-label-uid "SPD" ui-pad (ui-row 4) ui-label-w))
      (ui-curve sparks-id sp-spd-curve-uid (ui-row 4))
      (ui-label-slider sparks-id sp-grav-label-uid sp-grav-uid "GRAV" (ui-row 7)
                       ui-slider-w 9 0 30 0.5 0.1)
      ;; SIZE is an amount -> ribbon
      (ui-ribbon-label-slider sparks-id sp-size-label-uid sp-size-uid "SIZE" (ui-row 8)
                       ui-slider-w 0.35 0.05 2 0.05 0.01)
      (ui-label-slider sparks-id sp-seed-label-uid sp-seed-uid "SEED" (ui-row 9)
                       ui-slider-w 777 1 99999999 1 0)
      (ui-label-slider sparks-id sp-r-label-uid sp-r-uid "R" (ui-row 10)
                       ui-slider-w 1.0 0 1 0.05 0.01)
      (ui-label-slider sparks-id sp-g-label-uid sp-g-uid "G" (ui-row 11)
                       ui-slider-w 0.7 0 1 0.05 0.01)
      (ui-label-slider sparks-id sp-b-label-uid sp-b-uid "B" (ui-row 12)
                       ui-slider-w 0.3 0 1 0.05 0.01))))
