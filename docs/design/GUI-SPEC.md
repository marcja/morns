# morns — GUI spec (v1)

Status: **final design, ready to implement; §10 and §11 agreed 2026-12-17.** Decisions: D29–D32 (ADRs 0029–0032). Source mockups: the "morns plugin window" design canvas, https://claude.ai/artifact/2JwqpEMZE6gMcy75rVjqMq (three pages: default 4×, minimum 3×, large 6×).

This spec covers the **renderer** half of D18 (DESIGN.md §5.8): how the AppKit view draws the view model and turns mouse and keyboard input into view-model actions. The view model's existing behavior stays as specified in DESIGN.md. §10 lists the few view-model additions this design needs; they need Marc's approval before implementation, like any other change to DESIGN.md.

Everything is drawn with Core Graphics: flat fills, strokes, text, and simple linear gradients. No images except the script framebuffer. No animation except the encoder dot easing back (§6.2).

---

## 1. Principles

1. **The screen is the star.** Everything else is dimmer than the script's screen.
2. **Calm at rest, bright when touched.** Controls rest at a low contrast and brighten on hover, drag or press.
3. **Shape before color.** Every state that matters (held, latched, pressed, focused, status) differs by shape, not only by color or brightness.
4. **One rhythm.** 16 px margins and gaps everywhere; every element in a row is 24 px tall.
5. **Pixel-exact type.** Silkscreen at 8 px and 16 px only.

---

## 2. Tokens

### 2.1 Color

| Token | Hex | Used for |
|---|---|---|
| `color.well` | `#08090a` | Recessed areas inside the tray: log text box, grid well. Selected drawer tab background. |
| `color.tray` | `#0e0f11` | Drawer (log/grid) background; screen bezel. |
| `color.surface` | `#17181a` | Main panel background. Text on light fills (pressed key label, hint tags, selected size). |
| `color.line` | `#26282c` | Separator above the status band; log/grid well outline; window inner edge when not focused. |
| `color.raised` | `#2a2c30` | Background of an open panel toggle (LOG/GRID on). |
| `color.edge` | `#3a3d42` | Button borders at rest; disabled control rings and encoder dot. |
| `color.muted` | `#6a6f77` | Resting control rings; slash in the title; disabled control labels. |
| `color.dim` | `#858a92` | Secondary text (MORNS, XRUN 0, legend hints, unselected tabs); resting encoder dot; hover rings; encoder trail; fine-mode ring; window inner edge when focused. |
| `color.text` | `#c9ccd1` | Button labels and marks; pressed key fill. |
| `color.ink` | `#e8f0ff` | Primary text (script name); active control labels and dots; focus rings; status marks; hint tag background; held/latched marks. |
| `color.amber` | `#ffcf6b` | Warnings only: restarting/stopped status, xrun mark when count > 0, OPEN LOG button, warning lines in the log. |
| `color.black` | `#000000` | Outer edge of the window, tray top edge, bezel outer edge. |

Grid LED colors (not general UI tokens):

| Token | Value | Used for |
|---|---|---|
| `led.0` | `#2b2d31` | LED level 0 (unlit). |
| `led.15` | `#e8f0ff` | LED level 15. Level *l* = linear interpolation per channel from `led.0` to `led.15` at *l*/15, rounded. |
| `led.edge` | `#4e5258` | 1 px inner edge on every grid key that is not held or latched. |

Script screen (framebuffer) colors: level *l* (0–15) = linear interpolation from `#040405` (level 0) to `#e8f0ff` (level 15) at *l*/15. v1 uses this white tint only; the amber and warm tints on the canvas were exploration.

The host-side backdrop in the mockups (`#2b2b2b`) is not part of the plugin.

### 2.2 Type

| Token | Font | Size | Used for |
|---|---|---|---|
| `type.title` | Silkscreen Regular | 16 px | Header line: `MORNS / scriptname`. |
| `type.label` | Silkscreen Regular | 8 px | Every other UI label: buttons, control labels, status, tabs, legend, hint tags. |
| `type.log` | JetBrains Mono Regular | 11 px, line height 16 px | Log and REPL text and input. |

Rules:
- Silkscreen is drawn on a grid of one-eighth of the type size (glyph coordinates are multiples of 125 in a 1000-unit em; capitals are 5 units tall). It is crisp **only at 8 px and 16 px** (and at 12 px on 2× displays). Never use other sizes.
- Letter spacing 0. Position text baselines on whole points; at 1× backing scale, draw Silkscreen with antialiasing off (`CGContextSetShouldAntialias(ctx, false)`) so its pixels stay hard.
- Silkscreen draws lowercase as small capitals, so `awake` renders as AWAKE-style glyphs. Pass the script name through as written.
- Bundle both fonts in `Contents/Resources/fonts/` (both are SIL Open Font License; include the license files). Register them with `CTFontManagerRegisterFontsForURL` at plugin load, process scope.
- The script screen uses no font from this list: it is the framebuffer.

### 2.3 Spacing

Base unit 4. Scale: `2, 4, 6, 8, 10, 12, 16`.

| Token | Value | Used for |
|---|---|---|
| `space.margin` | 16 | Window margin on all four sides; drawer padding; gap between header, screen, controls row and status band. |
| `space.group` | 12 | Gap between controls in a group; gap between status-band items. |
| `space.inline` | 8 | Gap inside the title (`MORNS` `/` `awake`); gap between legend mark and text. |
| `space.mark` | 6 | Gap between a status mark or button mark and its text; grid key gap. |
| `space.button-x` | 10 | Horizontal padding inside buttons. |
| `space.bezel` | 6 | Screen bezel width around the framebuffer. |
| `space.well` | 9 | Grid well padding around the keys. |

### 2.4 Radius

| Token | Value | Used for |
|---|---|---|
| `radius.container` | 4 | Buttons, screen bezel, log box, grid well, drawer tabs (top corners only). |
| `radius.small` | 2 | Grid keys, hint tags. |
| Window corners | 0 | The host draws the window frame. The 8 px rounding in the mockups stands in for the host window edge; do not draw it. |

Keys and encoders are circles.

### 2.5 Stroke

| Token | Value | Used for |
|---|---|---|
| `stroke.hairline` | 1 | Separators, button borders, window edges, wells, fine-mode ring. |
| `stroke.mark` | 1.5 | Focus rings, panel-toggle mark, hollow booting mark, held/latched ring and its dark gap, Option glyph. |
| `stroke.control` | 2 | Key and encoder rings. |
| `stroke.trail` | 4, round caps | Encoder movement trail. |

### 2.6 Depth (the only gradients)

**Tray** (log and grid drawers):
1. Fill `color.tray`.
2. 1 px `color.black` line along the top edge.
3. Inner shadow below that line: vertical linear gradient over the top 8 px, black at 55% alpha at the top to 0% at 8 px. (CSS equivalent in the mockups: `inset 0 6px 8px -6px rgba(0,0,0,0.7)`.)

**Screen bezel** (same language as the tray):
1. Fill the bezel rect (`128s+12` × `64s+12`, radius 4) with `color.tray`.
2. Inner shadow along the top inside edge: same gradient as the tray.
3. 1 px `color.black` outline just outside the bezel rect.
4. 1 px line, white at 5% alpha, just below the black outline's bottom edge (light catching the lower lip).
5. Draw the framebuffer image last, inset 6 px, so no shadow ever falls on script pixels.

---

## 3. Layout

### 3.1 Anatomy (panels closed)

```
┌──────────────────────────────────────────────┐  ← view edge: 1 px black, then 1 px inner edge (§5.1)
│ 16                                           │
│   MORNS / awake                    [MAIDEN↗] │  header row, 24 tall
│ 16                                           │
│   ┌──────────────────────────────────────┐   │
│   │        screen bezel, 128s+12 wide     │   │  centered horizontally
│   │        (framebuffer 128s × 64s)       │   │
│   └──────────────────────────────────────┘   │
│ 16                                           │
│   (K1)(E1)              (K2)(K3)(E2)(E3)      │  controls row, 56 tall
│ 16                                           │
├──────────────────────────────────────────────┤  1 px color.line
│   ■ READY  XRUN 0       ⌥KEYS [□LOG] [□GRID] │  status band, 56 tall (item rows 24, centered)
└──────────────────────────────────────────────┘
╞══════════════ drawer (log or grid), optional ═╡
```

### 3.2 Geometry

Let `s` = screen scale (integer, ≥ 3; see §3.4). All values in points.

| Quantity | Formula |
|---|---|
| Content width `cw` | `max(348, 128s + 12, gridOpen ? 428 : 0)` |
| View width `W` | `cw + 32` |
| Top block height | `16 + 24 + 16 + (64s + 12) + 16 + 56 + 16 = 156 + 64s` |
| Status band height | `57` (1 px line + 56) |
| Log drawer height | `220` (1 px top line + 16 + 24 tab row + 163 log box + 16) |
| Grid key size `k` | `floor((cw − 108) / 16)`; never below 20 |
| Grid well | `16k + 108` wide × `8k + 60` tall |
| Grid drawer height | `8k + 133` (1 + 16 + 24 + 16 + well + 16) |
| View height `H` | top block + 57 + open drawer height (0, 220, or grid drawer) |

Why 348: the controls row needs 40+12+56 (K1, E1) + 40+12+40+12+56+12+56 (K2, K3, E2, E3) + 12 minimum between the groups.
Why 428: grid keys must be at least 20 pt for trackpad use (16 × 20 + 108).

### 3.3 Sizes

| Screen scale | Panels closed | Log open | Grid open | Grid key |
|---|---|---|---|---|
| **3× (minimum)** | 428 × 405 | 428 × 625 | 460 × 698 | 20 |
| **4× (default)** | 556 × 469 | 556 × 689 | 556 × 810 | 26 |
| 5× | 684 × 533 | 684 × 753 | 684 × 938 | 34 |
| **6× (large)** | 812 × 597 | 812 × 817 | 812 × 1066 | 42 |

Note: DESIGN.md §5.8 says the minimum fits the screen at 2×. Marc changed the minimum to 3× during design review; update DESIGN.md to match.

### 3.4 Resizing (CLAP `gui`)

- `can_resize` → true. `get_resize_hints`: horizontal and vertical resize allowed, `preserve_aspect_ratio` false.
- `adjust_size(w, h)`: choose the largest integer `s ≥ 3` whose layout size (§3.2, with the current drawer state) fits within `w × h`, and return that layout size. The window always snaps to a whole-number screen scale, so there is never leftover space.
- Minimum: the 3× size for the current drawer state.
- If a host ignores `adjust_size` and forces another size: compute the largest integer `s` that fits; center the whole layout horizontally and pin it to the top; fill the remainder with `color.surface`. If even 3× does not fit, scale the screen non-integer with nearest-neighbor sampling, down to 2× at the smallest, and keep the controls at full size.
- The controls never scale. Only the screen (and, in the grid drawer, the key size) changes with window size.

### 3.5 Drawer (log or grid)

- One drawer slot, below the status band. **LOG and GRID are mutually exclusive:** opening one closes the other; clicking the open one closes the drawer.
- On open: call `host->request_resize(W', H + drawerHeight)`, where `W'` is the width the drawer needs (`cw` rises to 428 for the grid at 3×).
- If the host refuses: keep the window size and shrink the screen scale so the layout fits (`s = floor((H − 57 − drawerHeight − 156) / 64)`); below 3×, use non-integer nearest-neighbor down to 2×. If even 2× does not fit, do not open the drawer and leave the button unpressed.
- On close: request the closed size at the current scale.
- Drawer state (none/log/grid) and window size are saved in plugin state (DESIGN.md §5.8).

---

## 4. Components

Coordinates are relative to each component's own box. "Hover" means the pointer is inside the hit area.

### 4.1 Window frame

| State | Drawing |
|---|---|
| Not focused | 1 px `color.black` at the view edge; 1 px `color.line` just inside it. |
| Keyboard focus (§6.5) | Inner line becomes `color.dim`. The `⌥ KEYS` cue appears in the status band. |

### 4.2 Header

- Left: `MORNS` (`type.title`, `color.dim`), gap 8, `/` (`color.muted`), gap 8, script name (`type.title`, `color.ink`). If no script is loaded, show `MORNS` alone.
- Truncate a long script name with `...` so it keeps ≥ 16 pt clear of the MAIDEN button.
- Right: MAIDEN button (§4.8).

### 4.3 Screen

- Framebuffer 128 × 64, 16 levels, drawn at `128s × 64s` with nearest-neighbor sampling (`kCGInterpolationNone`), centered horizontally, inside the bezel (§2.6).
- Build a `CGImage` from the view model's framebuffer each frame it changes (sequence counter), mapping levels through the 16-entry lookup table in §2.1.
- The framebuffer is not hit-testable.

### 4.4 Key (K1–K3)

Hit area: 40 × 40 circle. Ring: circle radius 19 centered in the box, `stroke.control`. Label: `type.label`, centered.

| State | Ring | Fill | Label | Extra |
|---|---|---|---|---|
| Idle | `muted` | none | `dim` | |
| Hover | `dim` | none | `ink` | |
| Pressed (mouse down or keyboard down) | `text` | `text` | `surface` | |
| Latched (Option-click, §6.3) | `text` | `text` | `surface` | 7 × 7 `ink` square tab at the top-right corner (box x 38–45, y −5–2), with a 2 pt `surface` outline. |
| Keyboard focus (Tab) | as current state | | | `ink` ring, 1.5 pt, 3 pt outside the key ring (radius 24.25). |
| Disabled (engine not ready) | `edge` | none | `muted` | No hover, no input, arrow cursor. |
| Option held (§6.4) | as current state | | label replaced by a hint tag | Tag: `ink` fill, radius 2, padding 2 × 4, text `surface` `type.label`: `1`, `2`, `3`. |

### 4.5 Encoder (E1–E3)

Hit area: 56 × 56 circle. Geometry, center (28, 28):
- Ring: radius 24, `stroke.control`.
- Dot: radius 4.5, center on the ring at angle θ (0° = 12 o'clock, clockwise).
- Trail (turning only): arc on radius 24, `stroke.trail`, `color.dim`, from θ − 40° to θ − 8° when turning clockwise (mirror for counterclockwise).
- Fine ring (Shift held while turning): radius 19, `stroke.hairline`, `color.dim`.
- Focus ring: radius 27, `stroke.mark`, `color.ink`.
- Label: `type.label`, centered.

| State | Ring | Dot | Label | Extra |
|---|---|---|---|---|
| Idle | `muted` | `dim`, θ = 0° | `dim` | |
| Hover | `dim` | `ink`, θ = 0° | `ink` | Cursor `NSCursor.resizeUpDownCursor`. |
| Turning (drag, scroll or keyboard) | `dim` | `ink`, θ moves | `ink` | Trail. Cursor hidden during drag. |
| Fine (Shift + turning) | `dim` | `ink` | `ink` | Trail + fine ring. |
| Keyboard focus (Tab) | `dim` | `ink` | `ink` | Focus ring. |
| Disabled | `edge` | `edge` | `muted` | No input, arrow cursor. |
| Option held | as current state | | label replaced by hint tag `Q A`, `W S`, `E D` | Same tag style as keys. |

Dot motion: θ += 15° per delta (24 positions per turn). After 1000 ms with no delta, θ eases back to 0° over 200 ms (ease-out); with Reduce Motion on, it snaps back with no animation. The dot shows recent movement, never a value.

### 4.6 Controls row

- Height 56; children vertically centered.
- Left group: K1, 12, E1, starting at the content's left edge.
- Right group: K2, 12, K3, 12, E2, 12, E3, ending at the content's right edge.
- The space between the groups absorbs any extra width (minimum 12).
- Each K/E pair is one accessibility group (§8.2).

### 4.7 Status band

Height 56 below a 1 px `color.line`; items vertically centered, 12 apart, padding 16 left and right.

Left side, in order:

| Item | Drawing |
|---|---|
| READY | 8 × 8 filled `ink` square, 6, `READY` (`text`). |
| BOOTING | 8 × 8 hollow square (`stroke.mark`, `ink`), 6, `BOOTING` (`text`), space, `SUPERCOLLIDER` (`dim`). |
| RESTARTING | 10 × 9 filled `amber` triangle (icon-status-stopped), 6, `RESTARTING` (`amber`). |
| ENGINE STOPPED | Same triangle, 6, `ENGINE STOPPED` (`amber`), 12, OPEN LOG button (§4.8, recovery style). |
| XRUN *n* | n = 0: `XRUN 0` in `dim`. n > 0: 9 × 8 `amber` outline triangle (icon-xrun), 5, `XRUN n` in `ink`. Show `999+` above 999. Count resets when a script loads. |

Right side, in order: `⌥ KEYS` cue, LOG toggle, GRID toggle.

| Item | Drawing |
|---|---|
| ⌥ KEYS cue | icon-option (9 × 7), 5, `KEYS`. Hidden (space kept) without keyboard focus; `dim` with focus; `ink` while hint tags show. |
| LOG / GRID toggle | §4.8 panel toggle. |

### 4.8 Buttons

All buttons: height 24, padding 0 × 10, `radius.container`, 1 px border, `type.label` text, centered vertically. Hit area = the button rect.

| Button | Idle | Hover | Active |
|---|---|---|---|
| **Panel toggle** (LOG, GRID): 7 × 7 square mark (`stroke.mark`, `text`), 6, label | border `edge`, no fill, mark hollow | border `dim` | Open: border `text`, fill `raised`, mark filled `text`. |
| **MAIDEN**: label, 6, icon-external (8 × 8) | border `edge`, no fill, text and icon `text` | border `dim`, text and icon `ink` | Pressed: fill `raised`. |
| **PORT menu** (grid drawer): `PORT n`, 8, icon-caret-down | border `edge` | border `dim` | Opens an `NSMenu` listing grid ports 1–4 with the current one checked. |
| **Recovery** (OPEN LOG, only in ENGINE STOPPED) | border `amber`, text `amber` | fill `amber` at 12% alpha | Click opens the log drawer. |
| **CLEAR** (log tab row): text only, `dim`, padding 0 × 4 | | text `ink` | Clears the visible log buffer. |

### 4.9 Log drawer

- Tray (§2.6), padding 16.
- Tab row, height 24: tabs `LOG`, `LUA`, `SCLANG`, 2 apart, each padding 0 × 12, radius 4 on top corners only. CLEAR at the right end.
  - Selected tab: fill `well`, text `ink`, 2 pt `ink` underline along its bottom edge inside the tab.
  - Unselected: no fill, text `dim`; hover text `text`.
- Log box: fills the rest; fill `well`, 1 px `line` outline, radius 4 except the top-left corner (0, where it meets the tabs), padding 8 × 12, `type.log`.
- Line colors: normal `text`; debug and shell `dim`; milestones (script `init()` done) `ink`; warnings and errors `amber`, with errors prefixed `ERROR`.
- Columns in the LOG tab: `HH:MM:SS`, two spaces, source padded to 8 (`engine`, `sclang`, `matron`, `shell`, `WARN`, `ERROR`), message. No wrapping; scroll horizontally if needed.
- LUA and SCLANG tabs are REPLs: history above (input lines prefixed `› ` in `ink`, results in `text`, indented 2), and an input line pinned to the bottom of the box: `›` prompt in `ink`, then an `NSTextField`-backed editor in `type.log`, `ink`, placeholder `lua expression` / `sclang expression` in `dim`. Up and Down recall history.
- Scroll to the bottom when new lines arrive, unless the user has scrolled up.

### 4.10 Grid drawer

- Tray (§2.6), padding 16, gap 16 between the header row and the well.
- Header row, height 24: `GRID 128` (`dim`), flexible space, legend (HELD, LATCHED), 16, PORT menu.
- Legend item: a 10 × 10 sample key (fill `muted`, held/latched rings as §4.11, with a `tray`-colored gap), 8, label in `text`.
- Well: `16k + 108` × `8k + 60`, fill `well`, 1 px `line` outline, radius 4, padding 9, keys `k × k` with 6 between them, centered horizontally in the drawer.
- Only the 128 (16 × 8) layout exists in the UI. Hardware grids of other sizes still work through serialosc.

### 4.11 Grid key

| State | Drawing |
|---|---|
| LED level *l* | Fill per §2.1, radius 2, 1 px `led.edge` inner edge. |
| Held (mouse down on it) | No inner edge. 1.5 pt `well`-colored gap around the key, then a 1.5 pt `ink` ring around that (radius follows: 3.5, then 5). Visible at every LED level, including 15. |
| Latched (Option-click) | Held ring, plus a 6 × 6 `ink` square tab off the top-right corner (x k to k+6, y −6 to 0), with a 1.5 pt `well` outline. |
| Hover | No change (the grid is an instrument; hover feedback would be noise). Cursor: pointing hand. |

---

## 5. Icons (SVG)

All icons use `currentColor`; the renderer fills or strokes with the token named in §4. Convert to `CGPath` at build time or draw directly; keep them at the listed size (do not scale).

`icon-external.svg` (MAIDEN), 8 × 8 drawn from a 10 × 10 box:
```svg
<svg xmlns="http://www.w3.org/2000/svg" width="8" height="8" viewBox="0 0 10 10"><path d="M3 1h6v6M9 1L1 9" fill="none" stroke="currentColor" stroke-width="1.6"/></svg>
```

`icon-caret-down.svg` (PORT menu), 8 × 6:
```svg
<svg xmlns="http://www.w3.org/2000/svg" width="8" height="6" viewBox="0 0 8 6"><path d="M1 1l3 3 3-3" fill="none" stroke="currentColor" stroke-width="1.5"/></svg>
```

`icon-option.svg` (⌥ KEYS cue), 9 × 7:
```svg
<svg xmlns="http://www.w3.org/2000/svg" width="9" height="7" viewBox="0 0 9 7"><path d="M0 0.75H2.5L6 6.25H9M5.5 0.75H9" fill="none" stroke="currentColor" stroke-width="1.5"/></svg>
```

`icon-status-ready.svg`, 8 × 8:
```svg
<svg xmlns="http://www.w3.org/2000/svg" width="8" height="8" viewBox="0 0 8 8"><rect width="8" height="8" fill="currentColor"/></svg>
```

`icon-status-booting.svg`, 8 × 8:
```svg
<svg xmlns="http://www.w3.org/2000/svg" width="8" height="8" viewBox="0 0 8 8"><rect x="0.75" y="0.75" width="6.5" height="6.5" fill="none" stroke="currentColor" stroke-width="1.5"/></svg>
```

`icon-status-stopped.svg` (RESTARTING, ENGINE STOPPED), 10 × 9:
```svg
<svg xmlns="http://www.w3.org/2000/svg" width="10" height="9" viewBox="0 0 10 9"><path d="M5 0L10 9H0Z" fill="currentColor"/></svg>
```

`icon-xrun.svg`, 9 × 8:
```svg
<svg xmlns="http://www.w3.org/2000/svg" width="9" height="8" viewBox="0 0 9 8"><path d="M4.5 0.8L8.3 7.4H0.7Z" fill="none" stroke="currentColor" stroke-width="1.4"/></svg>
```

`icon-panel-mark.svg` (LOG/GRID toggle; filled when open), 7 × 7:
```svg
<svg xmlns="http://www.w3.org/2000/svg" width="7" height="7" viewBox="0 0 7 7"><rect x="0.75" y="0.75" width="5.5" height="5.5" fill="none" stroke="currentColor" stroke-width="1.5"/></svg>
```
Open state: same rect with `fill="currentColor"`.

---

## 6. Interaction

### 6.1 Pointer

| Target | Action | Result |
|---|---|---|
| Key | Mouse down / up | Key down / key up to the script. Up is sent even if the pointer leaves the key. |
| Key | Option-click | Toggle latch (§6.3). |
| Encoder | Drag vertically | Up = positive delta. 1 delta per 4 pt. Cursor hidden; pointer decoupled (`CGAssociateMouseAndMouseCursorPosition(false)`) so drags never hit the screen edge; restore the cursor where the drag began. |
| Encoder | Shift + drag | Fine: 1 delta per 16 pt. |
| Encoder | Scroll (wheel or trackpad) over it | Accumulate `scrollingDeltaY`: 1 delta per line for wheels, per 4 pt for precise scrolling; Shift: 1 per 16 pt. Respect natural scrolling: content-up = positive. |
| Grid key | Mouse down | Grid key down. |
| Grid key | Drag across keys | Key down on entering each key, key up on leaving it; all up on mouse up. |
| Grid key | Option-click | Toggle latch. |
| LOG / GRID | Click | Open that drawer (closing the other), or close it if already open. |
| MAIDEN | Click | Launch the morns hub (DESIGN.md §5.10a). |
| OPEN LOG | Click | Open the log drawer on the LOG tab. |
| Status, title, screen | — | Not interactive. |

Hover feedback applies only to interactive items: keys, encoders, buttons, tabs. Grid keys show no hover.

### 6.2 Keyboard (only while the plugin has keyboard focus, §6.5)

| Keys | Action |
|---|---|
| `1` `2` `3` | K1–K3 down on key-down, up on key-up. |
| `Q` `W` `E` / `A` `S` `D` | E1, E2, E3: `Q`/`W`/`E` = +1, `A`/`S`/`D` = −1, one delta per key-down and per OS auto-repeat (§11.1). |
| Shift + encoder keys | Same; Shift does not change keyboard step size. |
| Tab / Shift-Tab | Move keyboard focus among K1, E1, K2, K3, E2, E3, MAIDEN, LOG, GRID, then drawer controls. |
| Space / Return on a focused key | Key down / up. |
| Up / Down arrows on a focused encoder | +1 / −1 delta. |

Chords work naturally: holding `1` while pressing `2` sends K1 down, K2 down, K2 up, K1 up, exactly as typed. Holding `1` while pressing `W` or `S` is K1+E2. Holding `3` while pressing `E` or `D` is the menu's K3+E3 fine adjust. Never debounce or reorder key events.

### 6.3 Latching (chords with one pointer)

- Option-click a key or grid key: if not latched, send key down and mark it latched; if latched, send key up and clear it.
- While a key is latched, other keys, encoders and grid keys work normally, so a mouse user can play K1+K2, K1+E2, hold-K1-then-K3 and long presses.
- A latched key ignores plain clicks (no double key-down).
- All latches release automatically (sending key up) when the engine restarts, a script loads, or the plugin GUI closes. The script must never start with a stuck key.

### 6.4 Shortcut hints

- When Option has been held for 300 ms with no mouse click and the plugin has keyboard focus, replace every key and encoder label with its hint tag (§4.4, §4.5), and turn the ⌥ KEYS cue `ink`.
- Releasing Option hides them at once. A mouse click while Option is down (a latch) cancels the timer.
- Tags replace labels in place; nothing else moves.

### 6.5 Keyboard focus

The plugin has keyboard focus when its window is key and the morns view (or one of its subviews) is first responder. Show focus with the window frame (§4.1) and the ⌥ KEYS cue. Without focus, shortcut keys go to the host and hint tags never show. Click anywhere in the plugin view to take focus.

### 6.6 Engine states

| View-model state | Screen | Status band | Controls |
|---|---|---|---|
| `ready` | Script framebuffer | READY | Live. |
| `booting` | Framebuffer as drawn by the engine (boot screen) | BOOTING SUPERCOLLIDER | Disabled. |
| restarting (heartbeat lost, respawning) | Last framebuffer, or the engine's stopped screen | RESTARTING | Disabled. |
| failed (3 restarts in a row failed) | Same | ENGINE STOPPED + OPEN LOG | Disabled. |

Disabled controls ignore input and show the arrow cursor. Drawer buttons, MAIDEN and the drawers stay usable in every state.

### 6.7 Timing summary

| Item | Value |
|---|---|
| Option hold before hint tags | 300 ms |
| Encoder dot ease-back delay | 1000 ms after the last delta |
| Encoder dot ease-back duration | 200 ms, ease-out (snap with Reduce Motion) |
| Restarts before ENGINE STOPPED | 3 consecutive failures |
| Screen redraw | On framebuffer sequence change, at most at display refresh |

No blinking, pulsing or other animation anywhere.

---

## 7. Drawing order and rendering notes (AppKit / Core Graphics)

1. One `NSView` subclass (`MornsView`), layer-backed, `isFlipped = true`, drawing everything in `draw(_:)`; text views (log, REPL input) are subviews placed inside the log box.
2. Order: surface fill → header → bezel and framebuffer → controls → separator and status band → drawer tray, wells, keys → window edges (last, on top).
3. Align all rects and hairlines to device pixels (`backingAlignedRect`); offset 1 px strokes by half a device pixel.
4. Redraw on view-model change; the framebuffer uses its own `CALayer` with `magnificationFilter = .nearest` so screen updates don't redraw the chrome.
5. Respect `NSWorkspace.accessibilityDisplayShouldReduceMotion` (§4.5) and `accessibilityDisplayShouldIncreaseContrast`: with Increase Contrast, use `dim` for resting rings and `text` for resting labels.

---

## 8. Accessibility

### 8.1 Contrast (on `color.surface` unless noted)

| Pair | Ratio | Target |
|---|---|---|
| `ink` text | 15.5 : 1 | ≥ 4.5 ✓ |
| `text` labels | 11.0 : 1 | ≥ 4.5 ✓ |
| `dim` secondary text | 5.1 : 1 (5.5 on tray, 5.7 on well) | ≥ 4.5 ✓ |
| `amber` warnings | 12.2 : 1 | ≥ 4.5 ✓ |
| Hint tag (`surface` on `ink`) | 15.5 : 1 | ≥ 4.5 ✓ |
| Resting control ring `muted` | 3.5 : 1 | ≥ 3 ✓ |
| Button border `edge` | 1.6 : 1 | Text label identifies the control; accepted. |
| Disabled controls | `edge` / `muted` | Exempt (inactive). |
| Grid key edge `led.edge` on well | ≈ 2.5 : 1 | Accepted: helps locate unlit keys; LED states use shape. |

State is never shown by color alone: status uses square / hollow square / triangle plus words; xruns add a triangle; open toggles fill their mark; selected tab is underlined; pressed fills; latched adds a corner tab; held adds a ring; focus adds a ring.

### 8.2 VoiceOver (`NSAccessibility`)

| Element | Role | Label | Value / actions |
|---|---|---|---|
| Screen | image | "Script screen: *scriptname*" | — |
| Key | button | "K1" … | `AXPress` = down + up; pressed state reported. |
| Encoder | slider (adjustable) | "E1" … | `accessibilityIncrement/Decrement` = ±1 delta; no value reported (endless). |
| K/E pair | group | "K1 and E1" … | — |
| Grid | table, 8 rows × 16 columns | "Grid" | Each cell: "row r column c, level l", plus "held" / "latched". `AXPress` = key down + up. |
| Toggles | toggle button | "Log", "Grid" | on/off. |
| Status | static text | Full status text, e.g. "Engine stopped. 12 audio dropouts." | — |

Hit targets: keys 40, encoders 56, buttons 24 tall, grid keys ≥ 20 (26 at default).

---

## 9. Canvas index

Design canvas: https://claude.ai/artifact/2JwqpEMZE6gMcy75rVjqMq

| Page | Boards |
|---|---|
| Default size · screen 4× | Default (not focused) · Keyboard focus · Option held · E2 dragging, K3 hovered, 3 xruns · E1 fine, K2 pressed · E3 focused · K1 latched, E2 dragging · Booting · Restarting · Restart failed · Log open · Log open (Lua tab) · Grid open · grid-keys part · Component states |
| Minimum · screen 3× | The same 13 window states at 3×. |
| Large · screen 6× | The same 13 window states at 6×. |

The "Component states" board shows every state of every component in §4 side by side.

---

## 10. View-model additions this design needs

**[AGREED] 2026-12-17 (Marc).** DESIGN.md §5.8 lists the view model as: screen framebuffer, encoder/key state, panel open/closed state, grid LED levels, log lines. The renderer above also reads:

1. Keyboard focus flag (window key + first responder).
2. Option-held flag with the 300 ms timer (§6.4).
3. Hover target and drag state (which control, Shift held).
4. Per-encoder last-delta direction and timestamp (dot angle, trail, ease-back).
5. Latched sets for K1–K3 and grid keys, with auto-release triggers (§6.3).
6. Engine status: ready / booting / restarting / failed, plus consecutive-failure count.
7. Xrun count since script load (bridge header already has the counter).
8. Drawer: none / log / grid (one value, replacing two booleans), selected log tab, REPL histories.
9. Grid port assignment for the panel's PORT menu.

---

## 11. Decisions (formerly open questions)

All **[AGREED] 2026-12-17 (Marc).**

1. **Encoder key direction:** Q/W/E = +1 (clockwise), A/S/D = −1. Update DESIGN.md §5.8, which reads as the reverse.
2. **Encoder sensitivity:** 4 pt per delta, 16 pt per delta with Shift, 15° dot step per delta. These are starting values, to be tuned with real scripts in Bitwig.
3. **Restart limit:** 3 consecutive failed restarts before ENGINE STOPPED. The engine supervisor (DESIGN.md §5.1) must stop respawning after the third failure, and must reset the count after a successful `ready`.
4. **Minimum size:** the screen at 3×, not 2×. Update DESIGN.md §5.8.

### DESIGN.md changes these require (applied in DESIGN.md v0.8)

- §5.8 Controls: "`Q/A`, `W/S`, `E/D` for E1–E3 down/up" → "`Q`/`W`/`E` turn E1–E3 up (+1), `A`/`S`/`D` turn them down (−1)".
- §5.8 Resizable window: "The minimum size fits the screen at ×2 plus the controls" → "The minimum size fits the screen at ×3 plus the controls (428 × 405 with panels closed)".
- §5.8 view model: add the items in §10 of this spec.
- §5.1 engine supervision: after 3 consecutive failed restarts, stop respawning and report `failed`; reset the count on `ready`.
- §5.8a software grid: the plugin UI offers only the 128 (16 × 8) layout; 64 and 256 hardware grids still work through serialosc.
- §5.8 keys: Option-click latches K1–K3 (and grid keys) so one pointer can play chords; latches release on engine restart or script load.
