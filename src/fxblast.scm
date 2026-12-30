#|
 | src/fxblast.scm — the BLAST layer group: the emissive dynamic mesh (analytic
 | sphere deformed by the noise volume) scaled along a radius curve and lifted
 | along a rise (z) curve.
 | Row map: 0 group label, 1 EN, 2..4 RADIUS curve, 5 NOISE, 6 SEED, 7 STRETCH,
 | 8..10 R/G/B, 11..13 RISE curve, 14 LIFE.
 |#
(define blast-id       (encode-uid mt-blast 0 pt-node 0))
(define bl-title-uid   (encode-uid mt-blast 0 pt-text 1))
(define bl-en-uid      (encode-uid mt-blast 0 pt-control 1))
(define bl-en-label-uid (encode-uid mt-blast 0 pt-text 2))
(define bl-rad-curve-uid (encode-uid mt-blast 0 pt-control 2))   ; RADIUS curve
(define bl-rad-label-uid (encode-uid mt-blast 0 pt-text 3))
(define bl-noise-uid (encode-uid mt-blast 0 pt-control 3))
(define bl-noise-label-uid (encode-uid mt-blast 0 pt-text 4))
(define bl-seed-uid (encode-uid mt-blast 0 pt-control 4))
(define bl-seed-label-uid (encode-uid mt-blast 0 pt-text 5))
(define bl-stretch-uid (encode-uid mt-blast 0 pt-control 5))
(define bl-stretch-label-uid (encode-uid mt-blast 0 pt-text 6))
(define bl-r-uid (encode-uid mt-blast 0 pt-control 6))
(define bl-g-uid (encode-uid mt-blast 0 pt-control 7))
(define bl-b-uid (encode-uid mt-blast 0 pt-control 8))
(define bl-r-label-uid (encode-uid mt-blast 0 pt-text 7))
(define bl-g-label-uid (encode-uid mt-blast 0 pt-text 8))
(define bl-b-label-uid (encode-uid mt-blast 0 pt-text 9))
(define bl-rise-curve-uid (encode-uid mt-blast 0 pt-control 9))   ; RISE (z) curve
(define bl-rise-label-uid (encode-uid mt-blast 0 pt-text 10))
(define bl-life-uid (encode-uid mt-blast 0 pt-control 10))          ; LIFE
(define bl-life-label-uid (encode-uid mt-blast 0 pt-text 11))

(define blast-width  (+ ui-pad ui-label-w ui-gap ui-slider-w ui-gap ui-val-w ui-pad))
(define blast-height (+ (ui-row 15) ui-row-h ui-pad))
(define blast-anchors ANCHOR_NONE)

(define (blast-descriptor)
  (apply append
    (list
      (list (sector ID: blast-id Width: blast-width Height: blast-height
                    Type: ST_NODE Label: "BLAST" Flags: 0))
      (list (ui-group-label blast-id bl-title-uid "BLAST" (ui-row 0)))
      (ui-toggle-label blast-id bl-en-uid bl-en-label-uid "EN" ui-pad (ui-row 1) 1)
      (list (ui-text blast-id bl-rad-label-uid "RAD" ui-pad (ui-row 2) ui-label-w))
      (ui-curve blast-id bl-rad-curve-uid (ui-row 2))
      (ui-label-slider blast-id bl-noise-label-uid bl-noise-uid "NOISE" (ui-row 5)
                       ui-slider-w 0.6 0 3 0.1 0.02)
      (ui-label-slider blast-id bl-seed-label-uid bl-seed-uid "SEED" (ui-row 6)
                       ui-slider-w 20260101 1 9999999 1 0)
      (ui-label-slider blast-id bl-stretch-label-uid bl-stretch-uid "STRETCH" (ui-row 7)
                       ui-slider-w 1.8 0.2 4 0.1 0.02)
      (ui-label-slider blast-id bl-r-label-uid bl-r-uid "R" (ui-row 8)
                       ui-slider-w 1.0 0 1 0.05 0.01)
      (ui-label-slider blast-id bl-g-label-uid bl-g-uid "G" (ui-row 9)
                       ui-slider-w 0.8 0 1 0.05 0.01)
      (ui-label-slider blast-id bl-b-label-uid bl-b-uid "B" (ui-row 10)
                       ui-slider-w 0.4 0 1 0.05 0.01)
      (list (ui-text blast-id bl-rise-label-uid "RISE" ui-pad (ui-row 11) ui-label-w))
      (ui-curve blast-id bl-rise-curve-uid (ui-row 11))
      (ui-label-slider blast-id bl-life-label-uid bl-life-uid "LIFE" (ui-row 14)
                       ui-slider-w 6 0.1 30 0.1 0.01)))))
