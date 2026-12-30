#|
 | src/sidebar.scm — the left-edge sidebar node type. A narrow strip glued to
 | the LEFT window border, full window height (LEFT|TOP|BOTTOM anchors).
 | Plain checkbox toggles (no icon assets in wool) show/hide the rack panels:
 | SCENE, LIGHT, BLAST, SPARKS, SMOKE, STATS. The C host polls them and flips
 | the panel nodes' visibility (field_set_node_visible).
 |#
(define sidebar-id     (encode-uid mt-sidebar 0 pt-node 0))
(define sb-scene-uid  (encode-uid mt-sidebar 0 pt-control 1))
(define sb-light-uid  (encode-uid mt-sidebar 0 pt-control 2))
(define sb-blast-uid  (encode-uid mt-sidebar 0 pt-control 3))
(define sb-sparks-uid (encode-uid mt-sidebar 0 pt-control 4))
(define sb-smoke-uid  (encode-uid mt-sidebar 0 pt-control 5))
(define sb-stats-uid  (encode-uid mt-sidebar 0 pt-control 6))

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
        (sector ID: sb-scene-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 0)
                Width: sb-check-side Height: sb-check-side
                Type: ST_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-light-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 1)
                Width: sb-check-side Height: sb-check-side
                Type: ST_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-blast-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 2)
                Width: sb-check-side Height: sb-check-side
                Type: ST_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-sparks-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 3)
                Width: sb-check-side Height: sb-check-side
                Type: ST_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-smoke-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 4)
                Width: sb-check-side Height: sb-check-side
                Type: ST_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0))
      (list
        (sector ID: sb-stats-uid NodeID: sidebar-id
                Left: sb-check-x Top: (sb-row 5)
                Width: sb-check-side Height: sb-check-side
                Type: ST_CHECKBOX DefaultValue: 1
                CoreType: F_CT_CONTROL Flags: 0)))))
