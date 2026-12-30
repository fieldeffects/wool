#|
 | src/sidebar.scm — the left-edge sidebar node type. A narrow strip glued to
 | the LEFT window border, full window height (LEFT|TOP|BOTTOM anchors).
 | Sprite-checkbox toggles show/hide the rack panels. Row order MATCHES the
 | left-column panel stack in init.scm (stats on top, then scene, light,
 | blast, sparks, smoke): STATS (the FPS panel), SCENE, LIGHT, BLAST, SPARKS,
 | SMOKE. The C host polls them and flips the panel nodes' visibility
 | (field_set_node_visible).
 |
 | Each toggle is an ST_SPRITE_CHECKBOX: the host attaches a 2-frame sprite
 | whose frames show the icon from assets/UI/icons/<name>.svg (#embed'ed —
 | rasterized at exactly the sprite size; on-disk SVG is the fallback).
 | Icons: scene = mountain.svg, stats = graph.svg (taken from loom's
 | assets/ui/icons), light/blast/sparks/smoke = wool's own SVGs. The glyph
 | is recolored (the icons are black-on-transparent): OFF tinted pal-icon-dim,
 | ON tinted pal-gray; a procedural circle is the last fallback.
 |#
(define sidebar-id     (encode-uid mt-sidebar 0 pt-node 0))
;; pt-control ids are sequential in ROW order (row 0 = top), matching the
;; left-column panel stack: stats, scene, light, blast, sparks, smoke.
(define sb-stats-uid  (encode-uid mt-sidebar 0 pt-control 1))   ; row 0 — STATS/FPS panel (topmost widget)
(define sb-scene-uid  (encode-uid mt-sidebar 0 pt-control 2))   ; row 1
(define sb-light-uid  (encode-uid mt-sidebar 0 pt-control 3))   ; row 2
(define sb-blast-uid  (encode-uid mt-sidebar 0 pt-control 4))   ; row 3
(define sb-sparks-uid (encode-uid mt-sidebar 0 pt-control 5))   ; row 4
(define sb-smoke-uid  (encode-uid mt-sidebar 0 pt-control 6))   ; row 5

(define sidebar-width  (ui-u 18))             ; 36 px strip
(define sidebar-height *wool-height*)
(define sidebar-anchors (logior ANCHOR_LEFT ANCHOR_TOP ANCHOR_BOTTOM))

;; Checkboxes: squares with side = panel width - 4, centered horizontally.
(define sb-check-side (- sidebar-width 4))
(define sb-check-x    (/ (- sidebar-width sb-check-side) 2))
(define sb-pitch      (+ sb-check-side ui-gap))
(define (sb-row n)     (+ sb-check-x (* n sb-pitch)))

(define (sidebar-descriptor)
  (apply append
    (list
      (list
        (sector
          ID:      sidebar-id
          Width:   sidebar-width
          Height:  sidebar-height
          Type:    ST_NODE
          Label:   "SIDEBAR"
          Flags:   0
        ))
      (list
        (sector ID: sb-stats-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 0)
                Width: sb-check-side Height: sb-check-side
                Type: ST_SPRITE_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-scene-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 1)
                Width: sb-check-side Height: sb-check-side
                Type: ST_SPRITE_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-light-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 2)
                Width: sb-check-side Height: sb-check-side
                Type: ST_SPRITE_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-blast-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 3)
                Width: sb-check-side Height: sb-check-side
                Type: ST_SPRITE_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-sparks-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 4)
                Width: sb-check-side Height: sb-check-side
                Type: ST_SPRITE_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-smoke-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 5)
                Width: sb-check-side Height: sb-check-side
                Type: ST_SPRITE_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0)))))
