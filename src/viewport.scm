#|
 | src/viewport.scm — the preview viewport node type (one node type per file).
 |
 | Loaded by the host after common.scm, before init.scm. Expects the host to
 | have bound *wool-width* / *wool-height* (window size), ST_VIEWPORT and
 | ST_ENVELOPE (the plugin sector type ids registered in src/wool.h).
 |#

(define viewport-id      (encode-uid mt-viewport 0 pt-node 0))
(define viewport-uid     (encode-uid mt-viewport 0 pt-control 0))
(define viewport-width  *wool-width*)
(define viewport-height *wool-height*)
(define viewport-anchors ANCHOR_ALL)

(define (viewport-descriptor)
  (list
    ;; Node frame — needed by field_resize_field's stencil restamping.
    (sector
      ID:      viewport-id
      Width:   viewport-width
      Height:  viewport-height
      Type:    ST_NODE
      Label:   "VIEWPORT"
      Flags:   0
    )
    ;; The viewport plugin entity — renders the preview scene (src/viewport.h).
    (sector
      ID:       viewport-uid
      NodeID:   viewport-id
      Left:     0
      Top:      0
      Width:    viewport-width
      Height:   viewport-height
      Type:     ST_VIEWPORT
      CoreType: F_CT_STATIC
      Flags:    0
    )
  ))
