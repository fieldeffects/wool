#|
 | src/scene.scm — the SCENE panel: preview-scene seed + REGEN, the TRIGGER
 | button (plays the authored effect at the centre of the scene), the TERRAIN
 | on/off toggle and SAVE / LOAD of the s7 effect table.
 | Row map: 0 title, 1 SEED, 2 REGEN + TRIGGER, 3 SAVE + LOAD, 4 TERRAIN, 5 name.
 |#
(define scene-id        (encode-uid mt-scene 0 pt-node 0))
(define sc-title-uid   (encode-uid mt-scene 0 pt-text 1))
(define sc-seed-uid    (encode-uid mt-scene 0 pt-control 1))
(define sc-seed-label-uid (encode-uid mt-scene 0 pt-text 2))
(define sc-regen-uid   (encode-uid mt-scene 0 pt-control 2))
(define sc-regen-cap-uid (encode-uid mt-scene 0 pt-text 3))
(define sc-trig-uid    (encode-uid mt-scene 0 pt-control 3))
(define sc-trig-cap-uid (encode-uid mt-scene 0 pt-text 4))
(define sc-save-uid    (encode-uid mt-scene 0 pt-control 4))
(define sc-save-cap-uid (encode-uid mt-scene 0 pt-text 5))
(define sc-load-uid    (encode-uid mt-scene 0 pt-control 5))
(define sc-load-cap-uid (encode-uid mt-scene 0 pt-text 6))
(define sc-terrain-uid (encode-uid mt-scene 0 pt-control 6))
(define sc-terrain-label-uid (encode-uid mt-scene 0 pt-text 8))
(define sc-name-uid    (encode-uid mt-scene 0 pt-text 7))

(define scene-width  (+ ui-pad ui-label-w ui-gap ui-slider-w ui-gap ui-val-w ui-pad))
(define scene-height (+ (ui-row 5) ui-row-h ui-pad))
(define scene-anchors ANCHOR_NONE)

(define sc-title-w (+ ui-label-w ui-gap ui-slider-w ui-gap ui-val-w))
(define sc-btn-w (/ (- scene-width (* 2 ui-pad) ui-gap) 2))
(define sc-b0-x ui-pad)
(define sc-b1-x (ui-next-x sc-b0-x sc-btn-w))

(define (scene-descriptor)
  (apply append
    (list
      (list (sector ID: scene-id Width: scene-width Height: scene-height
                    Type: ST_NODE Label: "SCENE" Flags: 0))
      (list (ui-text scene-id sc-title-uid "SCENE" ui-pad (ui-row 0) sc-title-w))
      ;; SEED — deterministic scene seed (tunes a parameter -> grip)
      (ui-label-slider scene-id sc-seed-label-uid sc-seed-uid "SEED" (ui-row 1)
                       ui-slider-w 20260101 1 9999999 1 0)
      (ui-button scene-id sc-regen-uid sc-regen-cap-uid "REGEN" sc-b0-x (ui-row 2) sc-btn-w)
      (ui-button scene-id sc-trig-uid sc-trig-cap-uid "TRIGGER" sc-b1-x (ui-row 2) sc-btn-w)
      (ui-button scene-id sc-save-uid sc-save-cap-uid "SAVE" sc-b0-x (ui-row 3) sc-btn-w)
      (ui-button scene-id sc-load-uid sc-load-cap-uid "LOAD" sc-b1-x (ui-row 3) sc-btn-w)
      ;; TERRAIN — on/off switch for the generated terrain block (default:
      ;; wool-terrain-on from tuning.scm, which is 0 = off)
      (ui-toggle-label scene-id sc-terrain-uid sc-terrain-label-uid "TERRAIN"
                       ui-pad (ui-row 4) wool-terrain-on)
      (list (ui-text scene-id sc-name-uid "" ui-pad (ui-row 5) sc-title-w)))))
