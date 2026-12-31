#|
 | src/scene.scm — the SCENE panel: preview-scene seed + REGEN, the TRIGGER
 | button (plays the authored effect at the centre of the scene), the TERRAIN
 | on/off toggle, SAVE / LOAD of the s7 effect table, and the TIMELINE:
 | PLAY/PAUSE + LOOP + a T scrub slider (a position -> ribbon style).
 | Row map: 0 title, 1 SEED, 2 REGEN + TRIGGER, 3 SAVE + LOAD, 4 TERRAIN,
 | 5 name, 6 PLAY + LOOP, 7 T, 8 RETRIGGER.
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
(define sc-play-uid    (encode-uid mt-scene 0 pt-control 7))
(define sc-play-cap-uid (encode-uid mt-scene 0 pt-text 9))
(define sc-loop-uid   (encode-uid mt-scene 0 pt-control 8))
(define sc-loop-label-uid (encode-uid mt-scene 0 pt-text 10))
(define sc-time-uid   (encode-uid mt-scene 0 pt-control 9))
(define sc-time-label-uid (encode-uid mt-scene 0 pt-text 11))
(define sc-retrig-uid (encode-uid mt-scene 0 pt-control 10))
(define sc-retrig-label-uid (encode-uid mt-scene 0 pt-text 12))

(define scene-width  (+ ui-pad ui-label-w ui-gap ui-slider-w ui-gap ui-val-w ui-pad))
(define scene-height (+ (ui-row 9) ui-row-h ui-pad))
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
                       ui-slider-w 20260101 1 99999999 1 0)
      (ui-button scene-id sc-regen-uid sc-regen-cap-uid "REGEN" sc-b0-x (ui-row 2) sc-btn-w)
      (ui-button scene-id sc-trig-uid sc-trig-cap-uid "TRIGGER" sc-b1-x (ui-row 2) sc-btn-w)
      (ui-button scene-id sc-save-uid sc-save-cap-uid "SAVE" sc-b0-x (ui-row 3) sc-btn-w)
      (ui-button scene-id sc-load-uid sc-load-cap-uid "LOAD" sc-b1-x (ui-row 3) sc-btn-w)
      ;; TERRAIN — on/off switch for the generated terrain block (default:
      ;; wool-terrain-on from tuning.scm, which is 0 = off)
      (ui-toggle-label scene-id sc-terrain-uid sc-terrain-label-uid "TERRAIN"
                       ui-pad (ui-row 4) wool-terrain-on)
      (list (ui-text scene-id sc-name-uid "" ui-pad (ui-row 5) sc-title-w))
      ;; timeline: PLAY/PAUSE + LOOP on row 6, the T scrub slider on row 7
      (ui-button scene-id sc-play-uid sc-play-cap-uid "PLAY" sc-b0-x (ui-row 6) sc-btn-w)
      (ui-toggle-label scene-id sc-loop-uid sc-loop-label-uid "LOOP" sc-b1-x (ui-row 6) 0)
      ;; T is a POSITION (effect time) -> ribbon style
      (ui-ribbon-label-slider scene-id sc-time-label-uid sc-time-uid "T" (ui-row 7)
                       ui-slider-w 0 0 60 0.5 0.1)
      ;; RETRIGGER — on (default): a new TRIGGER/LMB replaces all playing
      ;; explosions; off: old ones keep playing and a new one is added
      (ui-toggle-label scene-id sc-retrig-uid sc-retrig-label-uid "RETRIGGER"
                       ui-pad (ui-row 8) wool-retrig))))
