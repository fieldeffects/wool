#|
 | src/stats.scm — the stats panel node type (two text readouts set by the
 | host via field_set_text_data: FPS and the per-frame stats line).
 |#
(define stats-id     (encode-uid mt-stats 0 pt-node 0))
(define st-fps-uid   (encode-uid mt-stats 0 pt-text 1))
(define st-stats-uid (encode-uid mt-stats 0 pt-text 2))

(define stats-width  panel-w)                          ; same width as every other panel
(define st-line-w    (- stats-width (* 2 ui-pad)))     ; text lines span the content row
(define stats-height (+ (ui-row 1) ui-row-h ui-pad))  ; 2 text rows + padding
(define stats-anchors ANCHOR_NONE)

(define (stats-descriptor)
  (apply append
    (list
      (list (sector ID: stats-id Width: stats-width Height: stats-height
                    Type: ST_NODE Label: "STATS" Flags: 0))
      (list (ui-text stats-id st-fps-uid "FPS --" ui-pad (ui-row 0) st-line-w))
      (list (ui-text stats-id st-stats-uid "" ui-pad (ui-row 1) st-line-w)))))
