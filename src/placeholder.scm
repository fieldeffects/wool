#|
 | src/placeholder.scm — generic filler panel occupying the remaining
 | left-column space under the last rack panel, down to the window bottom.
 |#
(define placeholder-id (encode-uid mt-sidebar 0 pt-node 1))

(define placeholder-width (+ ui-pad ui-label-w ui-gap ui-slider-w ui-gap ui-val-w ui-pad))
(define placeholder-height
  (max 0 (- *wool-height*
     (+ stats-height scene-height light-height blast-height sparks-height smoke-height))))
(define placeholder-anchors ANCHOR_NONE)

(define (placeholder-descriptor)
  (apply append
    (list
      (list
        (sector
          ID:      placeholder-id
          Width:   placeholder-width
          Height:  placeholder-height
          Type:    ST_NODE
          Label:   "RACK"
          Flags:   0)))))
