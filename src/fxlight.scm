#|
 | src/fxlight.scm — the LIGHT layer group of the effect rack: one transient
 | point light (colour, intensity curve over lifetime, radius/attenuation,
 | position offset, lifetime, enable). Row map: 0 group label, 1 EN, 2..4 R/G/B,
 | 5..7 INTENSITY curve widget, 8 RADIUS, 9..11 OX/OY/OZ, 12 LIFE.
 |#
(define light-id       (encode-uid mt-light 0 pt-node 0))
(define lt-title-uid   (encode-uid mt-light 0 pt-text 1))
(define lt-en-uid      (encode-uid mt-light 0 pt-control 1))
(define lt-en-label-uid (encode-uid mt-light 0 pt-text 2))
(define lt-r-uid  (encode-uid mt-light 0 pt-control 2))
(define lt-g-uid  (encode-uid mt-light 0 pt-control 3))
(define lt-b-uid  (encode-uid mt-light 0 pt-control 4))
(define lt-r-label-uid (encode-uid mt-light 0 pt-text 3))
(define lt-g-label-uid (encode-uid mt-light 0 pt-text 4))
(define lt-b-label-uid (encode-uid mt-light 0 pt-text 5))
(define lt-int-curve-uid (encode-uid mt-light 0 pt-control 5))   ; INTENSITY curve
(define lt-int-label-uid (encode-uid mt-light 0 pt-text 6))
(define lt-radius-uid (encode-uid mt-light 0 pt-control 6))
(define lt-radius-label-uid (encode-uid mt-light 0 pt-text 7))
(define lt-ox-uid (encode-uid mt-light 0 pt-control 7))
(define lt-oy-uid (encode-uid mt-light 0 pt-control 8))
(define lt-oz-uid (encode-uid mt-light 0 pt-control 9))
(define lt-ox-label-uid (encode-uid mt-light 0 pt-text 8))
(define lt-oy-label-uid (encode-uid mt-light 0 pt-text 9))
(define lt-oz-label-uid (encode-uid mt-light 0 pt-text 10))
(define lt-life-uid (encode-uid mt-light 0 pt-control 10))
(define lt-life-label-uid (encode-uid mt-light 0 pt-text 11))

(define light-width  (+ ui-pad ui-label-w ui-gap ui-slider-w ui-gap ui-val-w ui-pad))
(define light-height (+ (ui-row 13) ui-row-h ui-pad))
(define light-anchors ANCHOR_NONE)

(define (light-descriptor)
  (apply append
    (list
      (list (sector ID: light-id Width: light-width Height: light-height
                    Type: ST_NODE Label: "LIGHT" Flags: 0))
      (list (ui-group-label light-id lt-title-uid "LIGHT" (ui-row 0)))
      (ui-toggle-label light-id lt-en-uid lt-en-label-uid "EN" ui-pad (ui-row 1) 1)
      (ui-label-slider light-id lt-r-label-uid lt-r-uid "R" (ui-row 2)
                       ui-slider-w 1.0 0 1 0.05 0.01)
      (ui-label-slider light-id lt-g-label-uid lt-g-uid "G" (ui-row 3)
                       ui-slider-w 0.55 0 1 0.05 0.01)
      (ui-label-slider light-id lt-b-label-uid lt-b-uid "B" (ui-row 4)
                       ui-slider-w 0.2 0 1 0.05 0.01)
      ;; INTENSITY curve over lifetime (widget spans rows 5..7)
      (list (ui-text light-id lt-int-label-uid "INT" ui-pad (ui-row 5) ui-label-w))
      (ui-curve light-id lt-int-curve-uid (ui-row 5))
      (ui-label-slider light-id lt-radius-label-uid lt-radius-uid "RADIUS" (ui-row 8)
                       ui-slider-w 10 1 40 0.5 0.1)
      ;; offsets are positions -> ribbon
      (ui-ribbon-label-slider light-id lt-ox-label-uid lt-ox-uid "OX" (ui-row 9)
                       ui-slider-w 0 -20 20 0.5 0.1)
      (ui-ribbon-label-slider light-id lt-oy-label-uid lt-oy-uid "OY" (ui-row 10)
                       ui-slider-w 0 -20 20 0.5 0.1)
      (ui-ribbon-label-slider light-id lt-oz-label-uid lt-oz-uid "OZ" (ui-row 11)
                       ui-slider-w 1.5 -20 20 0.5 0.1)
      (ui-label-slider light-id lt-life-label-uid lt-life-uid "LIFE" (ui-row 12)
                       ui-slider-w 1.2 0.1 8 0.1 0.01))))
