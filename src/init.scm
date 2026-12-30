#|
 | src/init.scm — wool's default layout (entry point).
 |
 | The host (src/wool.h) evaluates, in order: common.scm (helpers),
 | tuning.scm (tuning table), palette.scm (UI colours), one .scm per node
 | type, then this file. Each node type is instantiated with
 | (load-module "<prefix>") and placed with (place-node …).
 |
 | The C host reads back the published variables wool-viewport-node,
 | wool-viewport-uid and the control uids below to grab its handles.
 |#

(define wool-viewport-node (load-module "viewport"))
(place-node wool-viewport-node 0 0)

(define wool-sidebar-node (load-module "sidebar"))
(place-node wool-sidebar-node 0 0)

;; Panels stack FLUSH right of the sidebar strip (x = sidebar-width, each
;; top = previous bottom), top to bottom: stats, scene, light, blast, sparks,
;; smoke, then the placeholder fills the rest.
(define wool-stats-node (load-module "stats"))
(place-node wool-stats-node sidebar-width 0)

(define wool-scene-node (load-module "scene"))
(place-node wool-scene-node sidebar-width stats-height)

(define wool-light-node (load-module "light"))
(place-node wool-light-node sidebar-width (+ stats-height scene-height))

(define wool-blast-node (load-module "blast"))
(place-node wool-blast-node sidebar-width (+ stats-height scene-height light-height))

(define wool-sparks-node (load-module "sparks"))
(place-node wool-sparks-node sidebar-width
            (+ stats-height scene-height light-height blast-height))

(define wool-smoke-node (load-module "smoke"))
(place-node wool-smoke-node sidebar-width
            (+ stats-height scene-height light-height blast-height sparks-height))

(define wool-placeholder-node (load-module "placeholder"))
(place-node wool-placeholder-node sidebar-width
            (+ stats-height scene-height light-height blast-height sparks-height
               smoke-height))

;; Handles published for the C host (read back via s7_name_to_value).
(define wool-viewport-uid viewport-uid)
(define wool-sb-scene-uid sb-scene-uid)
(define wool-sb-light-uid sb-light-uid)
(define wool-sb-blast-uid sb-blast-uid)
(define wool-sb-sparks-uid sb-sparks-uid)
(define wool-sb-smoke-uid sb-smoke-uid)
(define wool-sb-stats-uid sb-stats-uid)
(define wool-sc-play-uid  sc-play-uid)
(define wool-sc-loop-uid  sc-loop-uid)
(define wool-sc-time-uid  sc-time-uid)
(define wool-fps-uid    st-fps-uid)
(define wool-stats-uid  st-stats-uid)
(define wool-sc-seed-uid  sc-seed-uid)
(define wool-sc-regen-uid sc-regen-uid)
(define wool-sc-trig-uid  sc-trig-uid)
(define wool-sc-save-uid  sc-save-uid)
(define wool-sc-load-uid  sc-load-uid)
(define wool-sc-terrain-uid sc-terrain-uid)
(define wool-sc-retrig-uid  sc-retrig-uid)
(define wool-sc-name-uid  sc-name-uid)
(define wool-lt-en-uid      lt-en-uid)
(define wool-lt-r-uid      lt-r-uid)
(define wool-lt-g-uid      lt-g-uid)
(define wool-lt-b-uid      lt-b-uid)
(define wool-lt-int-curve-uid lt-int-curve-uid)
(define wool-lt-radius-uid lt-radius-uid)
(define wool-lt-ox-uid     lt-ox-uid)
(define wool-lt-oy-uid     lt-oy-uid)
(define wool-lt-oz-uid     lt-oz-uid)
(define wool-lt-life-uid   lt-life-uid)
(define wool-lt-cr-curve-uid lt-cr-curve-uid)
(define wool-lt-cg-curve-uid lt-cg-curve-uid)
(define wool-lt-cb-curve-uid lt-cb-curve-uid)
(define wool-bl-en-uid     bl-en-uid)
(define wool-bl-rad-curve-uid bl-rad-curve-uid)
(define wool-bl-noise-uid  bl-noise-uid)
(define wool-bl-seed-uid   bl-seed-uid)
(define wool-bl-stretch-uid bl-stretch-uid)
(define wool-bl-rise-curve-uid bl-rise-curve-uid)
(define wool-bl-life-uid      bl-life-uid)
(define wool-bl-r-uid      bl-r-uid)
(define wool-bl-g-uid      bl-g-uid)
(define wool-bl-b-uid      bl-b-uid)
(define wool-sp-en-uid     sp-en-uid)
(define wool-sp-count-uid  sp-count-uid)
(define wool-sp-life-uid   sp-life-uid)
(define wool-sp-spd-curve-uid sp-spd-curve-uid)
(define wool-sp-grav-uid   sp-grav-uid)
(define wool-sp-size-uid   sp-size-uid)
(define wool-sp-seed-uid   sp-seed-uid)
(define wool-sp-r-uid      sp-r-uid)
(define wool-sp-g-uid      sp-g-uid)
(define wool-sp-b-uid      sp-b-uid)
(define wool-sm-en-uid     sm-en-uid)
(define wool-sm-life-uid   sm-life-uid)
(define wool-sm-emi-curve-uid sm-emi-curve-uid)
(define wool-sm-buoy-uid   sm-buoy-uid)
(define wool-sm-diss-uid   sm-diss-uid)
(define wool-sm-exp-uid    sm-exp-uid)
(define wool-sm-grid-uid    sm-grid-uid)
(define wool-sm-steps-uid   sm-steps-uid)
(define wool-sm-seed-uid   sm-seed-uid)
(define wool-sm-scale-uid  sm-scale-uid)
(define wool-sm-r-uid      sm-r-uid)
(define wool-sm-g-uid      sm-g-uid)
(define wool-sm-b-uid      sm-b-uid)
;; v2 NS solver widgets (schema keys solver/iterations/vorticity/temperature/
;; obstacles/mode/perturb/perturb-seed/hot + hot tint)
(define wool-sm-solver-uid sm-solver-uid)
(define wool-sm-iter-uid   sm-iter-uid)
(define wool-sm-vort-uid   sm-vort-uid)
(define wool-sm-temp-uid   sm-temp-uid)
(define wool-sm-obst-uid   sm-obst-uid)
(define wool-sm-mode-uid   sm-mode-uid)
(define wool-sm-pert-uid   sm-pert-uid)
(define wool-sm-pseed-uid  sm-pseed-uid)
(define wool-sm-hoten-uid  sm-hoten-uid)
(define wool-sm-hotr-uid   sm-hotr-uid)
(define wool-sm-hotg-uid   sm-hotg-uid)
(define wool-sm-hotb-uid   sm-hotb-uid)
