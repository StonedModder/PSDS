# Game-card coverflow spec (from unvalley.me/tools/game-card)

Reverse-engineered implementation reference for the PSDS coverflow. Every table below is a
transcription of shipped, content-addressed files, not an estimate. Where a number is my own
derivation for PSDS it is marked **(derived)**; where I could not observe something it is listed in
§1.3 rather than guessed.

---

## 1. What the page actually is, and how this was produced

### 1.1 The page is a *single-card turntable*, not a coverflow

The reference has no orbiting row of cards. It is one hero card on a turntable over a lit floor,
plus a plain grid of pre-rendered WEBP stills ("Cards made from other sites"). Evidence:

* The scene graph holds exactly one card group — `const card = new THREE.Group()` → `lift.add(card)`
  → `scene.add(lift)` — and nothing else but the room, softboxes, key light and two shadow planes.
  No `InstancedMesh`, no second card. [GC] L2531-2549.
* The "shelf" is a `<ul>` of `<img>`s: `src = /static/game-card/samples[/<kind>]/<host>.webp`,
  `width`/`height` from `{ ds: 288×305, "3ds": 306×305, gba: 497×301 }`, `loading="lazy"`.
  [PAGE] L698-747. I downloaded one: `github.com.webp` for `3ds` is a 306×305 WebP with alpha,
  7,192 bytes (WebP `VP8X` + `ALPH`), i.e. a pre-rendered still, not a live render.
* `mountGameCard()` is documented as "a game card you can spin" and exposes `setFaces/setShell/
  charge/reset/snapshot/dispose` — one card's controls. [GC] L1-26, L3182-3225.

**Consequence for PSDS:** the *arc/carousel placement* is ours (`coverflow/layout.py`), and it stays.
What we transplant from the reference is the **card itself**: its millimetre geometry, print layers,
material model, lighting rig, floor shadow and its rotation/drag/snap feel. §4 and §12 give the PSDS
numbers that make the reference card sit correctly in our existing arc.

### 1.2 Route used

REA could not reach a browser target, so the browser-target tools were unusable:

* `mcp__rea__list_browser_targets(cdp_endpoint=http://127.0.0.1:9222)` →
  `provider_unavailable / endpoint_unreachable`; nothing is listening on the debug port
  (`curl http://127.0.0.1:9222/json/version` → `Failed to connect`).
  `browser_cdp` → `CDP endpoint is not a WebSocket URL: 'http://127.0.0.1:9222'`.
  So `inspect_web_page`, `export_web_scripts`, `analyze_web_bundle`, `inspect_web_network_capture`,
  `trace_web_module_imports` and `observe_web_session` were all unavailable — they all require a live
  CDP page. **No REA capture exists for this page.**

Fallback actually used, in this order:

1. Plain HTTPS fetch of the page and every `/_next/static/chunks/*` and `/static/game-card/*` file
   (Appendix A has the exact commands, byte counts and SHA-256s). The `?v=` query on each
   `game-card/*` asset **is** the first 10 hex digits of its SHA-256, so these are pinned builds.
2. Static analysis of the minified bundles after pretty-printing with Prettier 3.3.3
   (`--parser babel --print-width 160`), which is what all line numbers below refer to.
3. One headless render for visual confirmation (Chromium, `--headless=new`, WebGL 2.0 via
   SwiftShader) to check layout box and appearance — see §1.3.

### 1.3 What could not be observed (do not treat as spec)

| # | Not observed | Why |
|---|---|---|
| 1 | Rotation confirmed by screenshot | I drove the page with synthetic CDP mouse/arrow-key input, but the captured frames were not distinguishable enough to confirm yaw; **all rotation/easing numbers are read from code only** ([GC] L2757-3003). |
| 2 | Real-GPU appearance, real DPR | Headless SwiftShader at `devicePixelRatio` 1. Appearance claims are about geometry/parameters, not about how their shader looks on hardware. |
| 3 | Live `/api/game-card` responses | Not needed — the response shape is fully visible in the consumer ([PAGE] L1783-1790, L1191-1193). |
| 4 | `DESIGN.md`, `print.ts` sources | Comments point at them ([GC] L196, L409, L822-828); `GET /static/game-card/DESIGN.md` and `/static/game-card/print.ts` are 404. The print module lives minified inside [PAGE] instead. |
| 5 | Any multi-card view | Does not exist in the shipped code (§1.1). |

Confirmed in the render: card is drawn front-on-and-slightly-turned inside a stage box that measured
**704 × 485 CSS px at dpr 1** (canvas backing store identical), WebGL 2.0, `role="img"`,
`aria-label` = the page's `cardLabel` string ([PAGE] L118, L1935-1948).

---

## 2. Sources

Line numbers below are formatted-copy lines of the byte-exact downloads in Appendix A.

| Tag | URL | Bytes | What it is |
|---|---|---|---|
| **[GC]** | `https://unvalley.me/static/game-card/game-card.js?v=1f2ebd07ba` | 128,497 | The card renderer (ES module, `export function mountGameCard(THREE, element, options)`). Header comment: "https://unvalley.me/tools/game-card". |
| **[LOAD]** | `https://unvalley.me/static/game-card/loading.js?v=5de7ef6d03` | 12,512 | Pre-3D 2D-canvas particle band + early prefetch; defines `window.gameCardLoading`. |
| **[PAGE]** | `https://unvalley.me/_next/static/chunks/3k_idfyah80xd.js` | 53,792 | The Next.js page chunk: URL params, controls, **and the whole print module** (label/back artwork). |
| **[THREE]** | `https://unvalley.me/static/game-card/three.js?v=0ad5b8886f` | 576,283 | "three.js r187 (MIT), only what game-card.js uses. Made by scripts/game-card-three.mts." (L1) |
| **[CSS]** | `https://unvalley.me/_next/static/chunks/246tn2n1wdhgh.css` | 205,394 | Tailwind output; stage classes; `@font-face`. |
| **[HOST]** | `https://unvalley.me/tools/game-card?type=3ds` | 58,651 | SSR shell. `?type=3ds` and `?type=ds` are **byte-identical** (same SHA-256): the card is client-rendered, the SSR shell carries no card markup. |

---

## 3. Card geometry

All card measurements are in **millimetres**, origin at the card's centre, `y` up, `z` toward the
viewer, front face at `z = +thickness/2`. The print module draws in **mm from the top-left, y down**
and converts with `at(x,y) = [x - w/2, h/2 - y]` ([GC] L261-262). 1 world unit = 1 mm.

### 3.1 Per-kind parameters

| Constant | DS | 3DS | GBA | Cite |
|---|---|---|---|---|
| `width` | 33 | **35.1** (incl. tab; `body` 33) | 57 | [GC] L33, L85-87, L117 |
| `height` | 35 | 35 (inherited) | 34.5 | [GC] L34, L117 |
| `thickness` | 3.2 (real card 3.8, reduced on purpose) | 3.2 | 6.6 | [GC] L35-36, L119-120 |
| `bevel` | 0.45 | 0.45 | 0.4 | [GC] L37, L122 |
| shell colour | `#3a403e` | `#cacac6` | `#55575a` | [GC] L32, L85, L116 |
| side step | `foot {from 29.6, inset 0.35}` (front and back) | front keeps `foot` 0.35; **back** uses `backFoot {from 28.4, inset 1.3}` | `lip {height 6.6, back 4.4, inset 1.4}` | [GC] L65, L104, L125, L290 |
| tab | — | `{bottom 6.1, round 0.5, fillet 1.0, top 0.6}` | — | [GC] L88-90 |
| print density | `pxPerMm 40`, `surfacePxPerMm 24` | same | `32 / 20` | [GC] L67-68, L160-161 |
| camera frame (half-extents) | `{width 36, height 30}` | same | `{42, 30}` | [GC] L69-71, L162 |
| particles | 60,000 | 62,000 | 110,000 | [GC] L73, L105, L163 |

### 3.2 Outline

Corner radii, mm, front view: **top-left 0.8, top-right 1.2, bottom-right 0.8, bottom-left 2.0**;
the left side steps in at the foot (DS) or the back's left side steps in further and higher (3DS);
the 3DS tab stands out past the right side and is filleted back into it ([GC] L284-341, L289).
The back outline re-cuts two features into the silhouette ([GC] L307-337):

* **contact slot** in the foot: walls at `contacts.left/right`, top at `contacts.top`, rounded inside
  0.3 / outside 0.2 mm ([GC] L54-63, L255);
* **side pocket** where a slot's spring catches the card: `NOTCH {top 17.6, bottom 20.6, depth 1.5,
  inner 0.4, outer 0.2}` ([GC] L252).

### 3.3 Solids

The body is **two extruded halves**, as a real shell is moulded, each with its own outline, each
`ExtrudeGeometry` with `bevelThickness = bevelSize = bevel`, `bevelOffset = -bevel`,
`bevelSegments 5`, `curveSegments 10`; they overlap by two bevels at mid-thickness ([GC] L625-644).
Front cap and back cap are re-extracted from the extrusion's top/bottom faces and re-emitted flat with
**UVs across the whole card** (back mirrored) and lifted `CAP_LIFT = 0.02 mm` off the surface to kill
z-fighting ([GC] L353-355, L650-675, L2600-2605).

Side UVs are **millimetres along the outline (u)** and **1 − z in mm (v)**, so one grain texture wraps
the whole perimeter with constant physical scale ([GC] L548-551, L1954-1958).

GBA-only shell construction (chamfered edge, rails, plate, board) is at [GC] L604-616, L697-749,
L770-819 — out of scope unless we ship a GBA card.

The contact slot is real geometry, not paint: a board plane `depth = 0.8 mm` under the back face
wearing the back's print, a bare board cut end `BOARD_THICKNESS = 0.6 mm`, and `count − 1 = 16` comb
ribs spanning `pitch − pad = 0.53 mm` ([GC] L777-810, L257, L54-63).

**No geometry is used for the label recess.** The sticker sits in a *modelled relief that exists only
in the normal map* (§7.1). That is the single most important geometry fact to carry over.

### 3.4 Label plate (front-face feature rectangle)

| | DS | 3DS | Cite |
|---|---|---|---|
| x, y (mm from top-left) | 3.0, 1.4 | 2.8, 2.0 | [GC] L42-43, L91-92 |
| width, height | 27.0 × 29.0 | 27.0 × 29.2 | [GC] L44-45, L93-94 |
| corner radius | 0.5 | 1.0 | [GC] L46, L96 |
| bottom-left chamfer | 1.2 | 1.8 | [GC] L47, L97 |
| top-right chamfer | 1.2 | 0 | [GC] L48, L98 |
| recess gap `labelGap` | 0.7 | 0.6 | [GC] L50, L100 |

The label path is the same rounded-rect-with-two-chamfers drawn twice: once as a clip for the print,
once as the relief for the surface map ([PAGE] L408-421, L435-437).

---

## 4. Camera, framing, projection

| Parameter | Value | Cite |
|---|---|---|
| Camera | `PerspectiveCamera(24, aspect, 10, 1000)` — 24° vertical FOV, near 10 mm, far 1000 mm | [GC] L2397 |
| Look-at target | `(0, -5, 0)` mm | [GC] L2398 |
| Distance | `max(frame.height / tan(fov/2), frame.width / (tan(fov/2) · aspect))` | [GC] L2934-2935 |
| Eye | `(0, distance · 0.16, distance)` | [GC] L2936 |
| `EXPOSURE` | 1.05 | [GC] L195 |
| Tone mapping | `THREE.NeutralToneMapping` | [GC] L2377 |
| Renderer | `antialias: true, alpha: true`, pixel ratio `min(dpr, 2)`, clear alpha 0 | [GC] L2374-2376 |

`frame` is a **half-extent** ("half the view the camera keeps in frame round its target (mm), each
way"): 3DS/DS `{36, 30}`, so the framed height is 60 mm and the card (35 mm tall) fills **58.3 %** of
the stage height. At a 122/100 stage the distance is height-limited: `d = 30 / tan 12° = 141.1 mm`,
giving 72.4 mm of visible width. Verified geometry: `2 · 141.1 · tan 12° = 60.0 mm` — consistent.

The floor is `y = −(FLOOR_REACH + FLOOR_GAP)` with `FLOOR_GAP = 6` and
`FLOOR_REACH = hypot(33, 35, 3.2)/2 = 24.11`, i.e. **y = −30.11 mm** — chosen so every kind of card
hangs the same height over its shadow ([GC] L178-179, L2543). That is 0.1 mm outside the framed
bottom edge, which is why the shadow has to fade before the picture ends (§6.3).

**PSDS (derived).** Our arc uses `FOCAL = CAM_DIST = 900` on a 512×288 screen, so the visible height
at the card plane is exactly 288 px (equivalent vertical FOV ≈ 18.2°, a longer lens than the
reference's 24°). To keep the reference's *apparent card size* rather than its FOV, scale by
`288 px / 60 mm = 4.8 px/mm` and set `CARD_W = CARD_H = 168` world units (`0.583 · 288`). Full 3DS
card is then 168.5 × 168 px; DS 158 × 168; thickness 15.4 px; bevel 2.2 px. Keep `FOCAL`/`CAM_DIST`
as they are — changing FOV to 24° would distort the arc's existing 18° step relationship.

---

## 5. Pose, motion and the input feel

Pose state is two scalars, `{ yaw, tilt }`, applied as **Euler XYZ** with `X = tilt`, `Y = yaw`,
`Z = 0` ([GC] L2757-2758, L3002). Rest pose `HERO = { x: −0.14 rad (−8.0°), y: −0.42 rad (−24.1°) }`
([GC] L194) — i.e. turned a quarter-ish to the right and tipped slightly down, which is why the right
side and the 3DS tab read in the still.

| Behaviour | Exact rule | Cite |
|---|---|---|
| Idle turntable | `yaw += (2π / 8) · dt` — 45 °/s, until the user first touches it; it re-arms only after a card is built | [GC] L190-191, L2954-2955, L2996 |
| Idle re-arm | after a build finishes: `idleAt = now + 1500 ms` | [GC] L214, L2996 |
| Drag → rotation | `radians = 6.5 / element.clientWidth`; `yaw += dx · radians`; `tilt = clamp(tilt + dy · radians, ±0.8)` — a drag across the full element turns the card 6.5 rad (372°) | [GC] L181, L2780, L2824-2826 |
| Tilt clamp | `TILT_LIMIT = 0.8 rad (45.8°)` — the card can never end up on its side | [GC] L183, L2772 |
| Drag → velocity | `v = 0.3·v + 0.7·(dx·radians/dt)`, `dt ≥ 1/240 s` | [GC] L2823-2828 |
| Throw | `v` clamped to `±MAX_THROW = 14 rad/s`; decays `v ·= exp(−dt · 2.6)` (τ = 385 ms) | [GC] L188, L192, L2840, L2966 |
| Pause kills throw | release later than 90 ms after the last move → `v = 0` | [GC] L2836-2839 |
| Tap | press that moves `< 6 px` and releases `< 350 ms` → flip one full turn | [GC] L185-186, L2816-2819, L2835 |
| Flip | target = `yaw + dir·2π`, snapped so the face you were looking at comes back: `base = HERO.y + (cos(yaw) > 0 ? 0 : π)` | [GC] L2783-2791 |
| Keys | Arrow ←/→/↑/↓ step `π/12 = 15°` per press, accumulated from the last goal so repeats add up; `Enter`/`Space` flip; `R` reset | [GC] L193, L2844-2867 |
| Reset | `yaw → HERO.y + round((yaw − HERO.y)/2π)·2π`, `tilt → HERO.x` — keeps whole turns so it never unwinds visibly | [GC] L2792-2796 |
| Any-goal easing | `k = 1 − exp(−dt · 9)` (τ ≈ 111 ms), snap when `|Δyaw|+|Δtilt| < 0.0005` | [GC] L2956-2963 |
| Reduced motion | no idle, `k = 40` (τ ≈ 25 ms), no bob, no particle shows | [GC] L2372, L2952, L2957, L3003 |
| Hover bob | `lift.y = sin(t_ms / 1100) · 0.7 mm` — 6.9 s period, ±0.7 mm, on a wrapper group so the shadow sees it | [GC] L2538-2539, L3003 |
| Touch | canvas `touch-action: pan-y` — horizontal drags are ours, vertical scroll stays the page's | [GC] L2380 |

**PSDS mapping (derived).** Our `animation.py` already uses a first-order lag `TAU = 0.08 s`,
`SNAP_EPSILON = 1e-3` — the same family as the reference's `1 − exp(−9 dt)` (τ = 0.111 s). Keep our
`TAU` (slightly snappier) and do **not** port the idle turntable: on a 9-card arc a perpetual spin is
noise. Port instead: the 45.8° tilt clamp idea as a no-op, the tap-vs-drag discrimination
(`6 px / 350 ms`), the "pause before release kills the throw" rule (90 ms), the throw ceiling
(recast as slots/s: `14 rad/s ÷ 0.314 rad per slot ≈ 44 slots/s` — cap at ~4), and the friction
τ = 385 ms. For drag gain: the reference's 6.5 rad across the element equals ~20.7 of our 18° slots,
far too fast for a row; use **≈ 4 slots across the element width** (0.0078 slots/px at 512 px).

---

## 6. Lighting, materials, shadow

### 6.1 Environment: a procedural photo studio, not an HDRI

`scene.environment` is a **PMREM-rendered procedural scene**, `pmrem.fromScene(studio(THREE), 0.03)`
([GC] L2391). `studio()` ([GC] L2037-2079) builds:

* a **room sphere**, radius 60 mm, 48×24 segments, `BackSide`, vertex-coloured by a three-stop
  vertical gradient: floor `#141416` → wall `#3a3a3d` → ceiling `#6e6e72`, with the wall→ceiling lerp
  driven by `up / 0.8` and wall→floor by `−up / 0.5`, `up = y / 60` — lighter at the ceiling, so top
  edges catch more than bottom ones ([GC] L2042-2053);
* six **`MeshBasicMaterial` planes** (`DoubleSide`, colour = `setScalar(intensity)`) as softboxes,
  each `lookAt(0,0,0)`:

| Role | w × h (mm) | intensity | position (mm) | Cite |
|---|---|---|---|---|
| Key: big box above, front, left of camera | 34 × 20 | 7.5 | (−16, 24, 18) | [GC] L2068 |
| Tall strip right — the line of light down the edges | 6 × 40 | 6.0 | (38, 4, 4) | [GC] L2070 |
| Fill from the front, low | 48 × 16 | 2.6 | (0, −4, 42) | [GC] L2072 |
| Kicker behind, left | 10 × 30 | 3.2 | (−38, 6, −18) | [GC] L2073 |
| Front-left box — the sheen the label shows in the first pose | 24 × 30 | 3.0 | (−36, 11, 25) | [GC] L2074-2076 |
| White card under the table | 70 × 70 | 0.8 | (0, −28, 0) | [GC] L2077-2078 |

Plus one real light: `DirectionalLight(0xffffff, 0.5)` at `(−20, 40, 30)` ([GC] L2393-2395).

**PSDS (derived):** this is directly re-implementable without an HDRI — 6 clamped box lobes plus a
vertical-gradient ambient term evaluated analytically in the fragment shader, or baked once into a
small cubemap (128² or 256² RGBA16F) if we want the same softbox shapes. No shadow map is involved
anywhere in the reference; all shading is analytic + the floor decal of §6.3.

### 6.2 Materials

Base plastic (`bodyMaterial`), [GC] L2406-2410 and constants [GC] L229-231:

| Slot | Value |
|---|---|
| `MeshPhysicalMaterial` colour | shell colour (`#cacac6` for 3DS, or the clear-shell colour) |
| `roughness` | `PLASTIC.sides = 0.6` |
| `normalMap` | generated side grain (§7.3), `normalScale (1,1)` |
| `opacity` | `PLASTIC.cover = 1.0` |

Printed faces (`faceMaterial`), [GC] L2414-2426 — note it is a **single material driven entirely by
maps**, no per-pixel branch in the shading model:

| Slot | Value | Why |
|---|---|---|
| `color` | `0xffffff`, `map` = the printed colour canvas | print is the albedo |
| `roughness` | 1 | multiplied by `roughnessMap` G → real roughness = G/255 |
| `metalness` | 1 | multiplied by `metalnessMap` B → metal only where the map says |
| `aoMap`, `roughnessMap`, `metalnessMap` | all the **same ORM texture** | one sampler, three channels |
| `clearcoat` | 0.6 | satin coat, not a mirror |
| `clearcoatRoughness` | `COAT_ROUGHNESS = 0.36` | × `clearcoatRoughnessMap` G |
| `clearcoatMap` | coat mask R (255 on ink/label, 0 on bare plastic) | coat only on the sticker |
| `clearcoatNormalMap` | 512² scratch/peel tile (§7.4), `clearcoatNormalScale 0.35` | micro-sheen breakup |
| `envMapIntensity` | 1.1 | ([GC] L2425) |

Board and hardware materials, [GC] L2483-2513: board edge `#9e8c62` r 0.85; board `#2f6b3c` r 0.55;
contacts `#d8b45f` r 0.3 m 1.0; chips `#1d1e20` r 0.5; capacitors `#b3966a` r 0.6; steel `#c6c9cd`
r 0.34 m 1.0.

Clear shell (the red/blue/green cartridges), [GC] L232-245, L2429-2479 — three blended passes with a
deliberate trick worth copying:

1. far walls drawn `BackSide`, `opacity 0.9`, `depthWrite false`, colour = `sqrt(plastic colour) · 1.1`;
2. near walls as an **additive-free multiply tint**: `CustomBlending` `blendSrc = ZeroFactor`,
   `blendDst = SrcColorFactor` — so two walls multiply to the plastic's colour;
3. the near walls' own surface, covering only `cover = 0.18`, with the specular *compensated* so a
   clear wall still shines like a solid one:
   `outgoingLight += totalSpecular · step(alpha, 0.99) · max(0, 0.6 / max(alpha, 0.05) − 1)`
   ([GC] L2135-2142). Wall tint is `sqrt()` of the picked colour because the framebuffer blends in
   display space ([GC] L2471-2476).

PSDS does not need the clear-shell path for a library shelf; keep it only if we ship transparent
shells as a cosmetic option.

### 6.3 Floor shadow: two analytic ellipses, no shadow map

Two coplanar quads at `y = floorY` and `y = floorY − 0.01` share one `ShaderMaterial`
([GC] L1969-2034, L2545-2549). Per frame the eight card corners are rotated to world, projected onto
the floor plane about the card's own width axis, and the axis-aligned extents become an ellipse
([GC] L2881-2926]). Layers:

| Layer | grow (mm) | stretch | round | blur `softness` (mm) | strength | Cite |
|---|---|---|---|---|---|---|
| contact shadow | 0.5 | 1.12 | 0.15 | `2.4 + gap·0.24` | `0.66 / (1 + gap/22)` | [GC] L2909 |
| ambient blob | 4.0 | 1.20 | 0.34 | `9 + gap·0.4` | 0.13 | [GC] L2910 |

where `gap = max(lowestCornerY − floorY, 0)` — the shadow softens and fades as the card rises
([GC] L2901, L2909-2910). Fragments:

```
alpha = strength · edge² · room
edge  = 1 − smoothstep(−softness, +softness, ellipseDistance(point, halfSize))
room  = smoothstep(−1, −1+0.200, ndc.y) · (1 − smoothstep(1−0.120, 1, |ndc.x|))     // SHADOW_FADE_FOOT/SIDE
```

([GC] L2029-2032, L1966-1967). `ellipseDistance` is a 4-step exact evolute walk, because a gradient
estimate broke along thin patches ("drew a hairline that thinned out and broke at the middle",
[GC] L1973-1976, L2009-2025). `room` is what lets a turned card's shadow run off the picture without
a hard cut. Shadow is also faded in over `SHADOW_IN = 600 ms` and scaled by the build progress
`0.3 + 0.7·built` ([GC] L215, L2924).

**This is the most transplantable single idea for PSDS:** per-card ellipse decals under the arc cost
two quads and no shadow map, and they respond correctly to the arc's per-card rotation.

---

## 7. Surface model: how relief, roughness and coat are encoded

### 7.1 The face "surface image" is a 3-channel specification, not art

Each face is printed **twice**: a **colour canvas** (what you see, `pxPerMm = 40`) and a **surface
canvas** (`surfacePxPerMm = 24`) whose pixels *mean* something:

| Channel | Meaning | Encoding | Cite |
|---|---|---|---|
| **R** | height | `200` = the face plane, `1 step = SURFACE_STEP = 0.005 mm` → byte = `200 + h/0.005` | [GC] L172-174, [PAGE] L259 |
| **G** | roughness | `0…255` → `roughness = G/255` | [GC] L2745, [PAGE] L259 |
| **B** | what it is | `0` plastic (grained) · `40` ink / embossed relief · `85` printed ink · `170` label coat · `255` metal | [GC] L16-18 (header), §7.2 below |

The same surface canvas is consumed twice:
* turned into **normal / ORM / coat** maps ([GC] L1669-1723), and
* used by the print module's per-pixel writers to *state* the relief it drew ([PAGE] L466-477).

Decoded material semantics in the renderer ([GC] L1685, L1707-1720):
`plastic = max(0, 1 − B/40)` (grain fades out on ink), `coated = 128 ≤ B ≤ 212`,
`metal = B > 212` (metalness 200, not 255: "a little short of a mirror, so they read gold in a dim
room").

### 7.2 Relief values used by the print, transcribed from [PAGE]

**3DS front** (L1361-1391) — note there is *no* relief for the printed ink: the title, bands and code
exist only in the colour canvas.

| Feature | Height (mm) | Roughness | B | Cite |
|---|---|---|---|---|
| bare shell face | 0 | 0.6 | 0 | L1382 |
| label recess (the gap ring around the sticker) | **−0.15** | 0.6 | 0 | L1382, L435-437 |
| sticker (label plate) | **−0.06** | 0.5 | 170 | L1382, L435-437 |
| two foot slots, `x = 0.5 w=0.16` and `x = 31.9 w=0.5`, `y 30.5…34.5` | −0.08 | 0.7 | 0 | L1384-1389 |

**DS front** (L1441-1460): the same well and plate with the numbers inlined (`−0.15 / 0.6 / 0` and
`−0.06 / 0.5 / 170`), plus a **triangular indent at the foot centre** — `(w/2 − 0.8, 32.5)`,
`(w/2 + 0.8, 32.5)`, `(w/2, 33.4)` at height −0.07, roughness 0.7, B 0 (L1453-1459).

**GBA only** (L1259-1359): moulded brow wall (`ec`, L1267/L1331), the embossed `B` seal
(`ed`, L1276/L1352, relief `u(−l, 0.42, 40)`), board silk at B 40/85, metal at B 255 —
these do **not** appear on a DS/3DS card.

So the sticker is a **90 µm step** off the face inside a **150 µm well** — the whole "sticker in a
recess" look comes from a normal map with three discrete levels plus a cavity term:
`cavity = max(0, (wide − raw) · SURFACE_STEP)`, `ao = 255 · max(0.28, 1 − cavity · 2.6)`
(`wide` = the same image blurred by `pxPerMm·0.35`, i.e. a cheap large-radius local mean).
Roughness wanders by `MOTTLE = 0.07` with a blotch field ([GC] L1676-1722, L220).

### 7.3 Plastic grain (sides and faces)

`noiseTile(size, seed)` = white noise, blurred twice with wrap-round, normalised to [−1,1]
([GC] L1415-1441). One tile of **5.3 mm** across, **0.0045 mm** deep ([GC] L217-218). Faces use it at
`round(5.3 · pxPerMm)`; sides get their own map: 128 px wide × `round(128·thickness/5.3)` tall
(77 px for 3.2 mm), with a **half-thickness seam groove** of depth 0.03 mm and σ = 0.05 mm where the
two moulded halves meet, and `texture.repeat = (1/5.3, 1/thickness)` ([GC] L1925-1959, L2721-2722).

### 7.4 Label coat: scratches + orange peel

* 512² tile of **240 hairlines**, 70 % of them within ±0.25 rad of 0.35 rad ("as a cloth wipes"),
  lengths `0.04…0.49` of the tile, width 0.5–1.3 px, alpha 0.12–0.67, drawn 9× so it tiles
  ([GC] L1471-1507).
* A **14-wave** low-frequency field (`|f| ≤ 22` cycles/tile, integer frequencies so it tiles,
  `PEEL_DEPTH = 0.8`) added to the scratch height — laminate "orange peel" ([GC] L1521-1541, L224).
* Scratch depth = `−R/255 + peel`, central differences → tangent-space normal ([GC] L1543-1554).
* Repeat on the face: `(width/16, height/16)` → 2.19 × 2.19 for a 3DS card ([GC] L222, L2723).
* Fingerprints: 2 thumbprint ovals (4.2–5.6 mm × 3–4 mm, ridge pitch `0.32 mm`) + one 32 × 4.4 mm
  wipe, placed in DS-card coordinates and remapped for other sizes, only dulling the coat
  (`coat G = 0.55 + marks·0.3`) ([GC] L1584-1635, L1717-1718).

All of this is **procedural, seeded, and identical every run** (`kept()` memo, LCG
`state·1664525 + 1013904223`) — nothing is fetched. For PSDS it collapses to one 256² RGBA normal tile
plus one 256² coat mask, both baked at build time.

---

## 8. Artwork: the layer stacks

The print module draws the label and the back **into the two colour/surface canvas pairs** at
`pxPerMm = 40` over the whole card, then clips to the label path. There is no separate sticker
geometry or sticker mesh. Order of painting, front, 3DS ([PAGE] L1360-1391):

| # | Layer | Geometry (mm from card top-left) | Paint | Cite |
|---|---|---|---|---|
| 1 | shell fill | whole card | `fillStyle = shell` (`#cacac6`) | L1366 |
| 2 | clip to label path | `label` rect, r 1.0, bottom-left chamfer 1.8, no top-right chamfer | `save/clip` | L1366, L408-421 |
| 3 | artwork or placeholder | `x = label.x`, `y = label.y + 5`, `w = 27`, `h = label.height − 5 − 3.4 = 20.8` | site image, `saturate(0.93) contrast(0.95)` | L1368, L423-431 |
| 4 | header band | `y = label.y … +5` full label width | solid `#f6f4ee` | L1369-1370 |
| 5 | title | centred at `label.y + 1.42`, width ≤ `label.width − 4` | `#1b1b1e`, one red letter `#d3241c` | L1371, L267-297 |
| 6 | publisher strip | `y = label.y + label.height − 3.4`, `h 3.4`, `x from label.x + 2.5`, room `w − 2.5 − 1.5 − 10.8` | white `#f6f4ee` + 1.7 mm icon + name in `#121214` | L1372-1374, L380-407 |
| 7 | code | right-aligned at `label.x + w − 1.5`, baseline `c + 1.7`, cap 0.95 | `#6d6c68`, mono 300 | L1374, L298-305 |
| 8 | die-cut hairline | label path stroke, `lineWidth 0.1 mm` | `rgba(255,255,255,0.3)` | L1375, L432-434 |
| 9 | surface pass | see §7.2 | height/roughness/B | L1379-1390 |

**DS** is a different design, not a restyle — order (bottom of [PAGE] L1393-1440), bands
`L = { top 4.6, publisher 2.4, code 4.2 }` ([PAGE] L190):

| # | Layer | Geometry (mm from card top-left) | Paint | Cite |
|---|---|---|---|---|
| 1 | shell fill + clip | as 3DS | `#3a403e` | L1398 |
| 2 | artwork | `y = label.y + 4.6`, `h = 29 − 4.6 − 2.4 − 4.2 = 17.8` | site image, same filters | L1400-1407 |
| 3 | header band | `label.y … label.y + 4.6`, full label width, lower edge stepped down `0.55 mm` at `±(8.3/2 ∓ 0.55/2) mm` from centre (`P = { width 8.3, depth 0.55 }` → two 0.55 × 0.55 mm prongs) | solid `#141416` | L190-191, L1408-1428 |
| 4 | title | centred at `label.y + 1.28`, width ≤ `label.width − 4` | cream `#f3f2ee` (both segments; the accent default equals the ink) | L1429, L267 |
| 5 | publisher strip | `y = label.y + h − 2.4 − 4.2 = 22.4`, `h 2.4`, `x from label.x + 1.7`, room `w − 1.7 − 1.7 − 14` | white `#f6f4ee` + 1.7 mm icon + `#121214` name | L1430, L380-407 |
| 6 | code band | `y = 24.8 … 29`, full label width | solid `#141416` | L1431-1432 |
| 7 | code | right-aligned at `label.x + w − 1.7`, baseline `label.y + h − 4.2 + 0.38·4.2 = 26.4`, cap 1.2 | `#b9b8b3`, mono 300 | L1433, L298-305 |
| 8 | paper grain | whole label clip, multiply | 128² noise tile, values `233…255`, scaled `0.06·pxPerMm` | L196-218 |
| 9 | die-cut hairline | label path, `0.1 mm` | `rgba(255,255,255,0.3)` | L1435-1438 |

So the DS label is *black band on top, cream art, white publisher strip, black code band* — the 3DS
label is the inverse: *cream band on top, art, cream strip with publisher and code sharing one line*.
DS has paper grain; the 3DS does not. GBA adds a moulded brow (a circular-segment wall) and a text
strip under the label ([PAGE] L1259-1359, L190).

On the surface pass a card gets only: the sticker well and plate (§7.2); a DS card a triangular indent
at the foot centre; a 3DS card the two foot slots. The moulded brow, the embossed seal
`B = { y 31.7, width 9.6, height 1.8, depth 0.35, draft 0.45, roughness 0.42, shade 0.08 }` and the
board silk are **GBA-only** ([PAGE] L195, L454-465, L1259-1359).

Back, DS/3DS — two passes again, colour first then surface ([PAGE] L1594-1729):

| # | Pass | Layer | Geometry | Paint | Cite |
|---|---|---|---|---|---|
| 1 | colour | shell fill | whole card | `fillStyle = shell` | L1615-1616 |
| 2 | colour | host in "dots" font, blurred | `y 17.3`, cap 1.55, tracking 0.186 em, `blur(0.02 mm)` | `rgba(14,13,16,0.9)` DS / `rgba(38,30,108,0.9)` 3DS | L1618-1622, L501 |
| 3 | colour | clip to the contact slot | roundRect `contacts.left … right`, `top … h+1`, radii 0.3 top / 0 foot | `clip` | L1625-1627, L482-484 |
| 4 | colour | board | mask `#5d8a48` to `y 32.4`, `#b09766` to `boardEnd 33.3`, 0.12 mm `#d8d2bf` lip | on `#2a262c` | L1628-1635 |
| 5 | colour | 17 gold pads | from `contacts.left`, `pitch 1.58`, `pad 1.05`, `y 26.4…32.4` | 5-stop gradient `#7a5f22→#c9a447→#e3c56c→#b8933c→#6e551d` | L1636-1645 |
| 6 | colour | warm sheen on the pads | `y 31…32.4` | `rgba(255,236,170,0.22)` | L1646-1650 |
| 7 | colour | silkscreen over the pads | `"  GITE W-01 C-17"`, mono 300, cap 0.8, one glyph per pad | `#e8ecdf` | L485-499, L1651 |
| 8 | colour | slot top shadow | 0.8 mm band below `contacts.top` | `rgba(0,0,0,0.55)→0` | L1652-1656 |
| 9 | colour | rib shadows | 0.22 mm each side of every rib | `rgba(0,0,0,0.42)→0` | L1657-1667 |
| 10 | surface | face | whole card | h 0, rough 0.6, B 0 | L1678-1679 |
| 11 | surface | recessed back panel | roundRect `(3.9, 2)`, `25.2 × 21.4`, r 0.8 | h −0.06, rough 0.6, B 0 | L1680-1683 |
| 12 | surface | site-name oval **and** the name inside it | rounded pill at `centre, y 8.9`, `height 3.4`, stroke 0.34 mm, name cap 1.8 | h +0.012, rough 0.52, B 0 | L1684-1698 |
| 13 | surface | model line | `y 12.9`, cap 1.05, tracking 0.063 em | h +0.012, rough 0.52, B 0 | L1699-1702 |
| 14 | surface | host in "dots", pressed in | `y 17.3`, cap 1.55 | h −0.055, rough 0.45, B 85 | L1703-1707 |
| 15 | surface | screw dimple | circle r 0.32 at `(31.2, 1.9)` | h −0.03, rough 0.5, B 0 | L1708-1711 |
| 16 | surface | slot floor / board / silk / pads | inside the slot clip | h 0 / 0.38 / 0.75 / +0.02; rough 0.9 / 0.38 / 0.75 / 0.16; B 0 / 85 / 85 / **255** | L1712-1727 |

Note the asymmetry worth remembering: the **front**'s ink has no relief at all, while the **back**
prints into the shell (oval, name and model line raised `0.012 mm`; the dotted host pressed
`0.055 mm`). That is what makes a DS/3DS card's back read as moulded-and-printed rather than
stickered.

### 8.1 Text rules (worth copying exactly — they are what makes the label read as a cartridge)

* **Title** = host split at the last dot: `[name, tld]`; name in "wordmark" style, tld in "heavy"
  style, **first letter of the TLD in the accent colour**, the rest in the ink colour; fitted by
  `min(1, availableWidth / measuredWidth)` then drawn with `letterSpacing = −0.02·cap` (wordmark) and
  `−0.03·cap` (heavy); cap height is solved from `measureText("H").actualBoundingBoxAscent/100`
  rather than trusting `fontSize` ([PAGE] L249-254, L267-297).
* **Publisher** = `siteName` if ≤ 14 chars, else the host's name part, truncated to 28 chars with an
  ellipsis measured glyph-by-glyph ([PAGE] L219-222, L242-245, L380-407).
* **Code** = `WEB-<first 3 alnum of the name part, uppercased, padded with X>-<region letter>-<region>`
  where region ∈ `{E USA, J JPN, K KOR, C CHN, P EUR, W <iso3>}` derived from the page language
  ([PAGE] L27-50). Observed in my render of `?type=ds` for the site's own card: **`WEB-UNVE-USA`**
  (`unvalley.me` → name part `UNVALLEY` → `UNV`, region `E`/`USA`); `github.com` yields
  `WEB-GITE-USA` by the same rule.
* **Accent colour** = site `themeColor` if it parses as a CSS colour, else the **saturation²-weighted
  mean of the artwork** (32×32 sample, weight `((max−min)/max)² + 0.01`, down-weighted when very dark
  or very light), else the same from the icon, else `#5b6cff` ([PAGE] L224-240, L1199-1213).
* **Artwork fitting** (`ea`, [PAGE] L323-353): if the aspect mismatch ≤ 0.08, plain cover-crop;
  otherwise sample the four 48 px edges, and where an edge is a near-uniform colour (σ ≤ 10) extend
  that colour into the letterbox instead of cropping, otherwise use a 24 px-wide blurred bleed.

---

## 9. Textures and assets: sizes, formats, provenance

Everything the 3D card uses is **generated at runtime on `<canvas>`**; the only files fetched are the
three JS bundles and the two "own site" pictures.

| Asset | Size | Format | Source | Cite |
|---|---|---|---|---|
| front colour | `round(w·40) × round(h·40)` = **1404 × 1400** (3DS), 1320 × 1400 (DS) | canvas → `THREE.Texture`, sRGB | drawn by [PAGE] print | [GC] L2735-2737, [PAGE] L260-266 |
| back colour | same | same | drawn by [PAGE] print | [PAGE] L1594-1729 |
| front/back surface | `round(w·24) × round(h·24)` = 842 × 840 (3DS), 792 × 840 (DS) | canvas | drawn by [PAGE] print | [GC] L67-68, [PAGE] L260-266 |
| normal / ORM / coat (per face) | surface size | `ImageData` → `CanvasTexture`, linear | generated from the surface image | [GC] L1669-1734 |
| side grain normal | 128 × 77 (3DS) | `CanvasTexture`, `RepeatWrapping` S, `ClampToEdge` T | `noiseTile` | [GC] L1925-1959 |
| scratch/peel normal | 512 × 512 | `CanvasTexture`, repeat 2.19² | procedural | [GC] L1471-1572 |
| board print (GBA only) | `PAK_BOARD.pxPerMm = 24` | `CanvasTexture`, sRGB, max anisotropy | procedural | [GC] L830, L2514-2527 |
| export snapshots (JPEG/PNG) | `snapshot(2048)` → PNG; the HTML/PNG exports re-print at **30 / 20 px/mm** to keep files small | JPEG q 0.86 (colour) + PNG (surface) | `toDataURL` | [GC] L3188-3201, [PAGE] L1255, L1846-1852 |
| own-site pictures | `/static/images/og.jpg`, `/static/favicons/apple-touch-icon.png` | JPEG/PNG | static | [PAGE] L876 (`eW`) |
| sample stills | 306 × 305 (3DS) / 288 × 305 (DS) / 497 × 301 (GBA) | WebP with alpha, ~7–9 KB | pre-rendered: `/static/game-card/samples[/3ds|/gba]/<host>.webp` | [PAGE] L698-732; verified `github.com.webp` 306×305, 7,192 B |
| OG card image | 1200 × 630 | PNG | `/static/images/game-card-og.png` | [HOST] L3736 |
| three.js | 576,283 B | ES module, r187, tree-shaken | `/static/game-card/three.js?v=…` | [THREE] L1 |

Footprint on the reference: two 1404 × 1400 RGBA colour canvases (≈ 7.9 MB each) plus 6 × 842 × 840
maps (≈ 2.8 MB each) ≈ **33 MB of texture**. The heavy per-pixel sums run in a `Worker` built from the
same source, with a 4 s readiness timeout and a synchronous fallback ([GC] L1736-1877).

**PSDS budget (derived):** we render 168 px cards on a 512 × 288 target, so 512² colour + 256²
normal/ORM/coat per face is ample (≈ 0.3 MB per card compressed), and the side grain (128 × 77) and
scratch (256²) tiles are **shared across every card**. Bake per card in `builder/`, not at runtime.

---

## 10. Interaction contract (the reference's, then PSDS's)

| Input | Reference behaviour | Cite |
|---|---|---|
| Pointer drag | yaw += dx·6.5/width, tilt clamped ±0.8, pointer capture, `cursor: grab/grabbing` | [GC] L2798-2843 |
| Tap | < 6 px and < 350 ms → one full turn in the last drag direction | [GC] L2834-2835 |
| Arrow keys | 15° steps, accumulate from goal | [GC] L2844-2861 |
| Enter / Space | flip | [GC] L2862-2864 |
| R | reset to whole turns from HERO | [GC] L2865-2867 |
| Focus ring | `[&_canvas:focus-visible]:outline-2` + `outline-offset-4` | [GC] L2380, [PAGE] L1935 |
| A11y | `role="img"` + full instruction `aria-label`; the page also prints a visible one-liner | [GC] L2382-2386, [PAGE] L118, L1952-1968 |
| Reduced motion | `prefers-reduced-motion` disables idle spin, bob, particle shows; eases 4.4× faster | [GC] L2372, L2952-2957, L3003 |
| Visibility | `IntersectionObserver` stops the rAF loop off-screen; `ResizeObserver` re-frames | [GC] L3016-3025 |
| **Gamepad** | **none — no Gamepad API anywhere in the shipped JS** | grep of [PAGE], [GC], [LOAD]: 0 hits |
| Sounds (optional) | WebAudio: flip/build clicks + `[659.25, 783.99, 880, 987.77, 1318.51]` Hz, stored on/off in `localStorage["ds:sound-on"]` | [PAGE] L517-543 |

**PSDS mapping:** we already have `Left/Right/A/D/dpad/L1/R1/Home/End` → `prev/next/first/last`
(`coverflow/animation.py`). Add: `A`/`Cross` = select/flip-in, `B`/`Circle` = back, hold `L2/R2` = fast
scroll (`first/last` already exists — bind fast-scroll to "repeat while held" at the same 0.08 s lag),
and the reference's tap-vs-drag slop for pointer input if we ever ship a pointer device. Keep
`role="img"`-style narration for the selected card.

---

## 11. What must come from a game dump vs what we draw ourselves

### 11.1 From the dump (per title, never synthesised)

| Output | Source in a 3DS dump | Notes |
|---|---|---|
| box/shelf art (front face) | `SMDH` icon + the title's **banner** (its animation frames and `CWAV` if we want motion); with no banner art, the `SMDH` short/long title for a text-only plate | SMDH icon is 48×48 RGB565 in the standard container; the banner is 256×128 RGB565. **(standard 3DS format, not observed on this page — confirm against our own `builder/preflight.py` output before quoting sizes in code.)** |
| title text (for the label header) | `SMDH` short title (and long title), per language | the reference's equivalent is `siteName`/`host` ([PAGE] L219-245) |
| publisher | `SMDH` publisher string | equivalent: `siteName` publisher strip ([PAGE] L380-407) |
| region | `SMDH` region lock / product code | equivalent: `E/J/K/C/P` letter ([PAGE] L27-42) |
| product code | `SMDH`/`NCCH`/`CCI` product code (`CTR-P-XXXX`) | equivalent: the `WEB-XXX-E-USA` code ([PAGE] L27-50) |
| theme/accent colour | derived from the box art (see 11.2) | reference: themeColor → art → icon → `#5b6cff` ([PAGE] L1199-1213) |
| save-file icon / extra art | optional; save data icons are separate assets | not used by the reference |

### 11.2 Drawn procedurally (identical for every title, generated once)

* the whole **card body** — outline, extruded halves, bevels, tab, foot slots, contact slot, ribs,
  board, side grain normal, seam groove (§3, §7.3);
* the **label chrome** — recess/plate relief, die-cut hairline, header band (including the DS band's
  stepped lower edge), publisher strip and icon well, code line, foot slots; for a GBA also the
  moulded brow and the embossed seal (§7.2, §8);
* the **coat** — scratches, orange peel, thumbprints (§7.4);
* the **back** — recessed panel, pads + silk, rib and slot shadows, host/dots text (§8);
* the **studio environment and floor shadow** (§6) — six softboxes, one directional, two ellipses;
* the **accent colour extraction** and all type fitting (§8.1).

### 11.3 PSDS kind mapping

`coverflow/card.py` currently draws a 150 × 200 portrait cover. For the reference's card family:

| kind | mm | px at 4.8 px/mm | CARD_W × CARD_H |
|---|---|---|---|
| 3DS | 35.1 × 35 × 3.2 | 168.5 × 168.0 × 15.4 | 168 × 168 |
| DS | 33 × 35 × 3.2 | 158.4 × 168.0 | 158 × 168 |
| GBA | 57 × 34.5 × 6.6 | 273.6 × 165.6 | 274 × 166 |

If we keep a portrait cover at all, keep it as a *separate* card kind — mixing a 150 × 200 cover into
an arc sized for 168 × 168 cards changes the overlap ratio from 50 % to 44 % and the arc reads
unevenly.

---

## 12. What the reference does *not* give us, and must be designed

Stated plainly so nobody implements a guess as a fact:

1. **Arc placement.** Nothing on the page places more than one card. Our `ARC_RADIUS 270`,
   `ANGLE_STEP 18°`, `MAX_VISIBLE_ANGLE 80°`, `FOCAL = CAM_DIST = 900` are ours and stay. At
   `CARD_W = 168`: neighbour offset `270·sin 18° = 83.4 px`, depth `270·(1−cos 18°) = 13.3 px`,
   overlap `1 − 83.4/168 = 50.4 %` — a sane carousel; ±4 cards visible inside the 80° cut.
2. **Dimming.** We already fade by angle (`DIMMING 0.55`, `MIN_ALPHA 0.45`, `layout.py`). The
   reference has no per-card dimming (one card), so keep ours; optionally add the reference's
   *environment* falloff instead — a card turned 80° away sees almost only the room's wall term.
3. **Selection transition / "reveal".** The reference's build show (particles + seam sweep,
   `GO 0.9 s`, `READ_PASS 1.6 s`, `BUILD 1.5 s`, `SEAM 2.6 mm`, ragged `1.2 mm` in `0.32 mm` grains,
   `HOLD 1500 ms`, `SHADOW_IN 600 ms`, [GC] L196-215, L2093-2157, L2972-3000) is a per-card
   *creation* animation. For PSDS the equivalent is "new title enters the arc": the seam sweep is a
   `discard` on `y > uTop` with a hashed grain, which is 12 lines of shader and cheap — but it is a
   *choice*, not a port requirement.
4. **Multi-card shadow overlap.** Two ellipses per card is fine, but their additive overlap needs a
   blend rule we choose (reference has one card: `transparent`, `depthWrite:false`, black with
   alpha). Start with premultiplied "darkest wins" (`blendEquation MIN`) if overlap looks dirty.

---

## 13. What we can legally reuse — code and art rights

**Short answer to *what we can legally reuse*: none of the reference's code or artwork. We
re-implement from the measurements in this document.** Concretely:

| Artefact | Status | What we may do |
|---|---|---|
| `three.js r187` subset at `/static/game-card/three.js` | **MIT** — its own first line says so: "three.js r187 (MIT), only what game-card.js uses." | Reusable with the MIT notice, including the tree-shaken bundle. PSDS renders through its own path (`Pillow` / OpenGL), so we most likely need none of it. |
| `game-card.js`, `loading.js`, the print module in [PAGE] | **No licence granted.** No `LICENSE`, no SPDX header, no notice in the file; the only header is a URL and a usage comment ([GC] L1-26). Default = all rights reserved. | Read it, measure it, re-derive the maths and the numbers in this document, and write our own implementation. **Do not** copy the file, its shader strings, or its canvases into PSDS, and do not `import()` it at runtime. |
| Their label/back artwork and the procedural maps | their output, and in the sample stills it embeds third-party marks (GitHub, Vercel, NASA…) | Not reusable. Regenerate every map from our own code with our own seeds and our own type. |
| The cartridge *shapes* (DS/3DS/GBA shell, tab, slot) | Nintendo industrial-design and trademark territory; the DS/3DS card geometry is a product silhouette, and "DS"/"3DS" are Nintendo marks. The reference itself is a fan/homage artefact, not a licence. | For a private, unshipped build we can model a 3DS-shaped card (PSDS already handles 3DS dumps). If PSDS is ever distributed, use our own generic card silhouette and our own wordmark; keep Nintendo marks out of the UI. |
| The webfonts (Anybody ~stretch 150/w400, Archivo ~stretch 125 w700/900 and w900, Barlow Semi Condensed 700, IBM Plex Mono 300, Doto 900) | identified from `@font-face` in [CSS] 02c0o1i9vm76u.css L1-130 and [PAGE] L170-188; each is published upstream under the SIL OFL (verify per family before shipping) | Do not hot-link or vendor **their** `.woff2` files. Take the upstream release of whichever family we keep, bundle its OFL text, and bake the label type at build time. |
| The `?v=<sha256[0:10]>` scheme, the URL parameters (`?type=`, `?color=`, `?site=`), the `WEB-…-USA` code format | unprotectable ideas / purely functional | Free to adopt; our code generates them. |

Bottom line: §3–§9 and the left-hand column of §10 are **facts about a public artefact**
(measurements, constants, orderings) that we re-express in our own code; the PSDS column of §10,
§11's mapping and §12 are our design. Nothing in this document is a copy of their source, and PSDS
ships none of their bytes.

---

## Appendix A — reproduction (exact commands, byte counts, hashes)

```
mkdir -p unv && cd unv
curl -sSL --compressed -o page_3ds.html 'https://unvalley.me/tools/game-card?type=3ds'
curl -sSL --compressed -o page_ds.html  'https://unvalley.me/tools/game-card?type=ds'
curl -sSL --compressed -o game-card.js 'https://unvalley.me/static/game-card/game-card.js?v=1f2ebd07ba'
curl -sSL --compressed -o three.js     'https://unvalley.me/static/game-card/three.js?v=0ad5b8886f'
curl -sSL --compressed -o loading.js   'https://unvalley.me/static/game-card/loading.js?v=5de7ef6d03'
curl -sSL --compressed -o page_chunk.js 'https://unvalley.me/_next/static/chunks/3k_idfyah80xd.js'
npx --yes prettier@3.3.3 --parser babel --print-width 160 game-card.js  > game-card.js.fmt
npx --yes prettier@3.3.3 --parser babel --print-width 160 loading.js    > loading.js.fmt
npx --yes prettier@3.3.3 --parser babel --print-width 160 page_chunk.js > page_chunk.js.fmt
```

| File | Bytes | SHA-256 |
|---|---|---|
| `page_3ds.html` (= `page_ds.html`, byte-identical) | 58,651 | `acfe6f2a731bec68ae510f6f5198a915aed6c8ad0accb80197f1427c5edbf197` |
| `game-card.js` | 128,497 | `1f2ebd07babe5289343d3c92d0349d8ef7794788c63295522adc0d3466774a28` |
| `three.js` | 576,283 | `0ad5b8886fd91feb9aa7c234ac259445f90e437ad0e9068dd59815cb369c54d7` |
| `loading.js` | 12,512 | `5de7ef6d034948b70f368ac16267e86341a6bd7d20cefe5d26cb072fb1df0eed` |
| `page_chunk.js` (`3k_idfyah80xd.js`) | 53,792 | `ebd5aa53c9a4c57cb0e6a0d61a503414785cac5a8f3b75d78a94cb4b4840fb72` |

The `?v=` values on the three `game-card/*` URLs are the first 10 hex digits of exactly these hashes
(`1f2ebd07ba`, `0ad5b8886f`, `5de7ef6d03`), so the hashes double as a version pin: if the site's bytes
change, the URL changes with them.

Line-number convention: **all `Lnnn` citations refer to the Prettier-formatted copies** produced by
the commands above (the served files are single-line minified; a bare `L1` would be meaningless), and
to the formatted [PAGE]/[GC]/[LOAD]/[CSS] files specifically.

## Appendix B — observed vs derived, one table

| Claim class | Source |
|---|---|
| Card dimensions, label/back layout, band heights, chamfers, slot/pin geometry | transcribed from [GC] + [PAGE] |
| Camera FOV/distance, exposure, tone mapping, materials, softboxes | transcribed from [GC] |
| Shadow ellipse maths, fades, gap response | transcribed from [GC] |
| Surface-map channel semantics, relief values, grain/scratch/smudge parameters | transcribed from [GC] + [PAGE] |
| Motion constants, easing, input thresholds | transcribed from [GC] |
| Texture sizes/formats, sample stills, OG image | transcribed from code + measured downloads |
| `CARD_W = 168`, `4.8 px/mm`, 50 % overlap, drag gain ≈ 4 slots/width, PSDS texture budget | **derived** (arithmetic shown inline) |
| Arc placement, dimming, entry animation, shadow overlap rule | **ours** — not in the reference (§12) |
| 3DS dump asset sizes (48×48 icon, 256×128 banner) | **standard 3DS format knowledge**, flagged in §11.1; verify against our builder |
