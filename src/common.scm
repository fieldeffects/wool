#|
 | src/common.scm — shared s7 helpers for wool's GUI layout scripts (cloned from
 | loom's editor/common.scm conventions: the `sector` macro turns keyword args
 | into a positional (create-sector-descriptor …) call; encode-uid/decode-uid are
 | the ONLY way to write a UID — a raw hex UID literal is a bug).
 |#

;;--------------------------------------------------------------------------
;; UID encoding: 32-bit identifier [ AA BB CC DD ]
;;   AA : module/node type, BB : id/position, CC : parameter type, DD : param id
;;--------------------------------------------------------------------------

(define (encode-uid mt mp pt pp)
  (logior (ash mt 24)
          (ash mp 16)
          (ash pt 8)
          pp))

(define (decode-uid data)
  (list (logand #xff (ash data -24))  ; mt
        (logand #xff (ash data -16))  ; mp
        (logand #xff (ash data -8))   ; pt
        (logand #xff data)))          ; pp

;;--------------------------------------------------------------------------
;; Standard UID namespaces — the ONLY way to write a UID (rule: a raw hex UID
;; literal is a bug). AA = module id (mt-* below), BB = position,
;; CC = parameter type (pt-* below), DD = sequential param id within that
;; (module, position, type). Decode any UID back with decode-uid.
;;--------------------------------------------------------------------------

;; AA — module / node type.
(define mt-viewport #x01)
(define mt-sidebar  #x02)
(define mt-stats    #x03)
(define mt-scene    #x04)
(define mt-light    #x05)
(define mt-smoke    #x08)

;; CC — parameter type within a module.
(define pt-node    #x00)   ; the ST_NODE carrier entity
(define pt-control #x01)   ; interactive control: slider, checkbox, button, viewport, curve
(define pt-text    #x02)   ; text: title, label, caption, value readout

;;--------------------------------------------------------------------------
;; Small utilities.
;;--------------------------------------------------------------------------

(define (control-counter initial)
  (let ((n initial))
    (lambda ()
      (let ((val n))
        (set! n (+ n 1))
        val))))

(define (partition-keywords args)
    (let loop ((lst args) (acc '()))
        (if (null? lst)
            (reverse acc)
            (loop (cddr lst)
                (cons (cons (car lst) (cadr lst)) acc)))))

(define (merge-defaults defaults pairs)
    (map (lambda (d)
        (let ((found (assq (car d) pairs)))
            (if found (cdr found) (cdr d))))
            defaults))

;;--------------------------------------------------------------------------
;; (sector Key: value …) -> (create-sector-descriptor …) with defaults.
;; Argument order is fixed positionally and must match s7_sector_descriptor
;; in field/field_s7.h: id node_id l t w h type subtype default min max
;; step_coarse step_fine radio_id label flags callback_target core_type
;; aux_x aux_y callback_event.
;;--------------------------------------------------------------------------

(define-macro (sector . args)
    (let* ((pairs (partition-keywords args))
        (defaults '((ID:                . -1)
                    (NodeID:            . 0)
                    (Left:              . 0)
                    (Top:               . 0)
                    (Width:             . 10)
                    (Height:            . 10)
                    (Type:              . 0)
                    (SubType:           . 0)
                    (DefaultValue:      . 0.0)
                    (RangeMin:          . 0.0)
                    (RangeMax:          . 100.0)
                    (StepCoarse:        . 1.0)
                    (StepFine:          . 0.1)
                    (RadioID:           . 0)
                    (Label:             . "")
                    (Flags:             . 0)
                    (CallbackTarget:    . 0)
                    (CoreType:          . 0)
                    (AuxX:              . 0)
                    (AuxY:              . 0)
                    (CallbackEvent:     . 0)
                )
            )
         )
    `(create-sector-descriptor ,@(merge-defaults defaults pairs))))

;;------------------------------------------------------------------------
;; Layout rules — every length in a node script is an integer multiple of
;; the basic grid unit ui-unit (via ui-u); positions come from ui-row /
;; ui-next-x / ui-ctrl-x. No magic numbers in node files.
;;
;; Dense grid: 2 px between elements (ui-gap). The font glyph is 8x8
;; (ui-text-h); every element is one text line plus 1 px above and below
;; (ui-row-h = 10): rows, sliders, buttons, checkboxes AND text lines all
;; share that height.
;;------------------------------------------------------------------------

(define ui-unit 2)                                  ; basic grid size (pixels)
(define (ui-u n) (* n ui-unit))                     ; n grid cells -> pixels

(define ui-margin  (ui-u 6))                        ; window edge <-> docked panel (unused by the flush stack)
(define ui-pad     (ui-u 4))                        ; panel inner padding (content origin)
(define ui-gap     (ui-u 2))                        ; between elements
(define ui-text-h  (ui-u 4))                        ; font glyph height (8x8)
(define ui-row-h   (+ ui-text-h ui-unit))           ; ELEMENT height = text + 1 px above/below
(define ui-btn-h   ui-row-h)                        ; button height
(define ui-check   ui-row-h)                        ; checkbox edge (square)
(define ui-row-pitch (+ ui-row-h ui-gap))           ; top-to-top pitch of content rows
(define ui-label-w  (ui-u 48))                      ; label column width (12 glyphs — full-word captions)
(define ui-slider-w (ui-u 56))                      ; slider width (a value readout follows)
(define ui-val-w   (ui-u 32))                       ; value readout width (8 glyphs)
(define ui-curve-h (ui-u 16))                       ; curve widget height (32 px)
;; Every docked panel (scene/light/smoke/stats) uses THIS width — panels must
;; all be the same size, so they share one formula instead of re-deriving it.
;; (Defined after all components above so the references resolve.)
(define panel-w    (+ ui-pad ui-label-w ui-gap ui-slider-w ui-gap ui-val-w ui-pad))

;; Top of content row n.
(define (ui-row n) (+ ui-pad (* n ui-row-pitch)))
;; x of the control column (right of the label column).
(define ui-ctrl-x (+ ui-pad ui-label-w ui-gap))
;; x just right of a control at x with width w (one gap later).
(define (ui-next-x x w) (+ x w ui-gap))

;; --- shared composite controls (each returns a list of sectors) -----------

;; A transparent text line at (x, row) with width w.
(define (ui-text node uid text x row w)
  (sector ID: uid NodeID: node
          Left: x Top: row Width: w Height: ui-row-h
          Type: ST_TEXTBOX Label: text CoreType: F_CT_STATIC Flags: TRANSPARENT))

;; A section group label (e.g. "LIGHT") spanning the content row.
(define (ui-group-label node uid text row)
  (ui-text node uid text ui-pad row
           (+ ui-label-w ui-gap ui-slider-w ui-gap ui-val-w)))

;; A plain toggle checkbox at (x, row) with its caption right of it.
(define (ui-toggle-label node check-uid label-uid text x row dv)
  (list
    (sector ID: check-uid NodeID: node
            Left: x Top: row Width: ui-check Height: ui-check
            Type: ST_CHECKBOX DefaultValue: dv
            CoreType: F_CT_CONTROL Flags: 0)
    (sector ID: label-uid NodeID: node
            Left: (ui-next-x x ui-check) Top: row
            Width: ui-label-w Height: ui-row-h
            Type: ST_TEXTBOX Label: text CoreType: F_CT_STATIC Flags: TRANSPARENT)))

;; A slider at (x, row) with width w.
;; Slider visual styles (field SubType): SS_GRIP draws a grip thumb at the
;; value — for sliders that TUNE a parameter (rates, colours, seeds, offsets).
;; SS_RIBBON fills the track from start to the value — for sliders that
;; represent an AMOUNT (counts, sizes, grid/step counts). Rule of thumb:
;; "how much/many" -> ribbon, "how strongly/which way" -> grip.
(define (ui-slider-style node uid x row w style dv mn mx sc sf)
  (sector ID: uid NodeID: node
          Left: x Top: row Width: w Height: ui-row-h
          Type: ST_SLIDER SubType: style
          DefaultValue: dv RangeMin: mn RangeMax: mx StepCoarse: sc StepFine: sf
          CoreType: F_CT_CONTROL Flags: 0))
(define (ui-slider-at node uid x row w dv mn mx sc sf)
  (ui-slider-style node uid x row w SS_GRIP dv mn mx sc sf))
(define (ui-ribbon-at node uid x row w dv mn mx sc sf)
  (ui-slider-style node uid x row w SS_RIBBON dv mn mx sc sf))

;; Label column + slider + VALUE READOUT: the readout's uid is slider-uid +
;; #x1000 (the parameter-type byte bumped — all control uids live below
;; #x1000 per module, so readout uids are collision-free by construction).
(define (ui-label-slider-style node label-uid slider-uid text row slider-w style dv mn mx sc sf)
  (list
    (sector ID: label-uid NodeID: node
            Left: ui-pad Top: row Width: ui-label-w Height: ui-row-h
            Type: ST_TEXTBOX Label: text CoreType: F_CT_STATIC Flags: TRANSPARENT)
    (ui-slider-style node slider-uid ui-ctrl-x row slider-w style dv mn mx sc sf)
    (sector ID: (+ slider-uid #x1000) NodeID: node
            Left: (ui-next-x ui-ctrl-x slider-w) Top: row
            Width: ui-val-w Height: ui-row-h
            Type: ST_TEXTBOX Label: "" CoreType: F_CT_STATIC Flags: TRANSPARENT)))
(define (ui-label-slider node label-uid slider-uid text row slider-w dv mn mx sc sf)
  (ui-label-slider-style node label-uid slider-uid text row slider-w SS_GRIP dv mn mx sc sf))
(define (ui-ribbon-label-slider node label-uid slider-uid text row slider-w dv mn mx sc sf)
  (ui-label-slider-style node label-uid slider-uid text row slider-w SS_RIBBON dv mn mx sc sf))

;; The envelope (curve editor) widget — ST_ENVELOPE, the dedicated field
;; plugin field/plugins/envelope.h — spanning the content row:
;; (ui-curve node uid row) -> sector list.
(define (ui-curve node uid row)
  (list
    (sector ID: uid NodeID: node
            Left: ui-pad Top: row
            Width: (+ ui-label-w ui-gap ui-slider-w ui-gap ui-val-w)
            Height: ui-curve-h
            Type: ST_ENVELOPE CoreType: F_CT_STATIC Flags: 0)))

;; Text pixel width: one 8px glyph advance per character.
(define (text-w s) (* (string-length s) ui-text-h))

;; A momentary button at (x, row) with width w, plus its caption as a
;; TRANSPARENT textbox CENTRED over it.
(define (ui-button node btn-uid cap-uid text x row w)
  (let* ((tw (text-w text))
         (cw (if (< tw (- w (* 2 ui-gap))) tw (- w (* 2 ui-gap))))
         (cx (+ x (/ (- w cw) 2))))
    (list
      (sector ID: btn-uid NodeID: node
              Left: x Top: row Width: w Height: ui-btn-h
              Type: ST_MOMENTARY Label: text CoreType: F_CT_CONTROL Flags: 0)
      (sector ID: cap-uid NodeID: node
              Left: cx Top: row
              Width: cw Height: ui-row-h
              Type: ST_TEXTBOX Label: text CoreType: F_CT_STATIC Flags: TRANSPARENT))))
