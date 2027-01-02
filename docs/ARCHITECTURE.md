# Musa CAD — Architecture

This document describes the engine and records the design behind individual
features. Sections with phase numbers are implementation history; those numbers
are not release versions. For current behavior, use the source and
[command status](COMMANDS.md). For planned work, use the
[roadmap](ROADMAP.md) and linked issues.

The [wiki](https://wiki.musacad.org/developer/) has the build guide and codebase tour.
This file stays next to the source so implementation changes can update it directly.

## Modules / targets

| Target            | Kind       | Responsibility |
|-------------------|------------|----------------|
| `musacad_core`    | static lib | Math, generational handles, SoA `GeometryStore`, `IGeometryKernel` + `NativeKernel2D`, threading primitives, snapshots, spatial index. Warnings are errors here. |
| `musacad_render`  | static lib | Backend-agnostic RAII GPU abstraction (OpenGL 4.1 backend) + camera, grid, viewport renderer consuming snapshots. |
| `musacad_command` | static lib | Table-driven alias parser, per-command state machines, coordinate parsing, REPL/history. |
| `musacad_ui`      | static lib | Qt6 frame: ribbon, viewport host, command line, status bar, crosshairs. |
| `musacad_app`     | executable | `main()`, thread orchestration. |

`musacad_core` has **no dependency** on render/command/ui/Qt — it is the
headless heart of the engine.

## Threading model

The UI and geometry worker communicate through commands and snapshots. On Linux
and Windows, rendering normally runs on a third thread. macOS renders on the GUI
thread to meet Cocoa/OpenGL requirements; the geometry worker remains separate.
The usual three-thread layout is:

```
 UI / Command thread          Geometry / Compute thread        Render thread
 (Qt event loop, input)  ───▶ (owns SoA GeometryStore,    ───▶ (owns GPU device/
        Command msgs           applies commands, runs          swapchain, draws
        on MPSC queue          IGeometryKernel, builds         latest snapshot
                               render snapshots)               lock-free)
```

* **UI→Geometry:** `MpscQueue<Command>` — mutex + `condition_variable_any` with
  `wait_pop(stop_token)`. The command rate is low and bursty, so a lock here is
  the right tool: simple and sanitizer-clean. _(core, Phase 2)_
* **Geometry→Render:** `TripleBuffer<RenderSnapshot>` — lock-free SPSC; the
  renderer never stalls compute (see below). _(core, Phase 2)_
* `GeometryEngine` owns the store, kernel, queue and triple buffer, and runs the
  geometry worker on a `std::jthread` + `std::stop_token`. Stop is clean: the
  stop token wakes `wait_pop`, the loop exits, and the destructor joins. No
  detached threads, no manual join races. _(core, Phase 2)_

## Multi-document model (Phase A)

N drawings are open at once, but there is still **ONE engine, ONE viewport, ONE renderer,
ONE command queue, ONE snapshot triple buffer** — multi-document is a layer *above* the
threading model, not a fork of it.

**Per-document vs global.** Per-document state (the `GeometryStore`, spatial index,
undo/redo op-log, selection set, dirty flag, document version, pending-dim + grip-drag
state) is bundled in `GeometryEngine::DocState`. Global state stays on the engine: the
kernel, the MPSC command queue, the snapshot triple buffer, the worker thread, view-scale
/ tessellation buckets, input state (cursor/pick/osnap), and the status feedback channel.
The **camera is per-document** but lives UI-side (a `docId → Camera2D` map in the
viewport), since panning/zooming is pure CPU and never touches the geometry thread.
**LWDISPLAY** is treated as global (app-wide), matching AutoCAD.

**The document registry belongs to the geometry engine.** The engine owns the
stores, so a UI-thread document manager must not access them directly. The engine keeps the **active** document's heavy state in its live members (so
all single-document code is unchanged) and **parks** inactive documents' state in a
`docId → DocState` map. `GeometryStore`/`SpatialGrid` are movable, so a switch is a
move-swap of those members — no copy, no churn at the ~200 `store_` call sites.

**One engine, swappable active document.** Tab actions are geometry-thread commands:
`SwitchDocumentCommand{id}` parks the active doc and unparks the target (the next
snapshot is built from the new store); `CreateDocumentCommand` / `CloseDocumentCommand`
add/remove documents; `OpenDocumentCommand` gains a `new_tab` flag (the UI always opens
into a new tab). `NewDocumentCommand` still means "reset the active document in place"
(internal/test resets). The cross-document snapshot transition is **tear-free for free**:
the triple buffer doesn't care which document a snapshot was built from — a snapshot built
for doc A renders for doc A, and the next published one is doc B's.

**The UI is a pure view of the snapshot.** `RenderSnapshot` carries `documents`
(`{id, name, path, dirty}` per open doc, in tab order) + `active_document_id`; the
`FileTabs` strip, the window title, and Save's target path are all derived from it. The
viewport caches that list for the GUI thread; clicking a tab / Ctrl+Tab submits a
`SwitchDocumentCommand` (cancel-on-switch: an in-flight command is cancelled). Closing a
dirty tab (or quitting with dirty tabs) prompts Save/Discard/Cancel and flushes the queued
saves before teardown; closing the last tab resets it to an empty drawing (never zero
tabs).

**Cross-document clipboard (Phase B).** Copy/Cut/Paste (Ctrl+C/X/V) move entities BETWEEN
documents. The clipboard is an engine-global, geometry-thread-owned buffer (NOT parked
per-document, so it survives switching/closing the source) that snapshots the captured
entities PLUS the source document's named tables (layers, dimstyles, block defs). Paste
recreates into the active document, remapping every layer/dimstyle/block reference by
NAME via the store's get-or-add accessors (the same `add_layer`/`add_dimstyle`/`add_block`
pattern DXF import uses), creating any missing in the target; pasting an INSERT deep-copies
its block-definition closure (nested inserts + block-internal layers remapped). All on the
geometry thread, one undo group, the UI never touches a store. Layer/dimstyle/block AND
font references are all remapped (top-level text fonts travel as names; MLeader + block-
internal fonts remap via a snapshotted source font table). A self-referential or cyclic
block definition (malformed input) is broken with an in-progress guard rather than
recursing forever. Tab-to-tab drag is the same path: dragging a selection onto another
document's tab does copy → switch → paste.

### Snapshot handoff: triple buffer with an atomic latest-ready index

**Decision.** The geometry→render handoff uses a **lock-free single-producer /
single-consumer triple buffer** (`include/musacad/core/threading/triple_buffer.hpp`),
not a seqlock.

**Why triple buffer over seqlock.** The read/write rates are sharply asymmetric:
the render thread reads continuously at display refresh (144Hz+), while geometry
writes are infrequent and bursty (the user edits occasionally). A seqlock makes
the *reader* retry whenever it races a write; with a large snapshot payload a
retry means re-reading everything. A triple buffer instead gives the reader its
own buffer that the writer never touches, so the reader **never retries and
never blocks the writer** — it always has a complete, internally-consistent
snapshot. The cost is one extra buffer (three instead of one), which is cheap
and exactly the trade we want for a renderer that must not stall compute.

**Publish cost is O(1) in scene size.** A publish happens on every cursor move (the
snap candidate and hover ride the snapshot), so anything in it proportional to the
drawing is paid per mouse move. Each slot therefore carries two producer-side stamps
(`copied_geometry_id`, `copied_selection_build`): the scene arrays are copied into a
slot only when that slot does not already hold the current geometry-cache build, and the
selection highlight + property summary likewise only when the selection or the edit
state changed. After three publishes every slot has the current scene, and from then on
a cursor move copies nothing proportional to the drawing. The geometry-cache id never
resets, so a slot stamp cannot collide across documents.

**Mechanism.** Three buffers and three roles — `write_` (producer-owned),
`read_` (consumer-owned), and the index packed into an atomic `shared_` (low 2
bits = index, bit 2 = "fresh"). The three indices `{0,1,2}` are always a
permutation across these roles. `publish()` exchanges the producer's index into
`shared_` and takes back whatever index was there; `acquire()` (only if the
fresh bit is set) exchanges the consumer's index into `shared_` and takes the
freshly published one. Because the operation is an *exchange*, the partition
stays a permutation, so the producer's current write buffer is never the
consumer's current read buffer — no two threads ever touch the same buffer.

**Memory ordering (correctness argument).**
* `read_`/`write_` are touched only by their owning thread, so they need no
  synchronization.
* The producer writes `buffers[i]` and then publishes index `i` with a
  **release** exchange (`memory_order_acq_rel`). Those writes are
  sequenced-before the release.
* The consumer reads `shared_` with **acquire**, and if fresh, performs an
  **acquire** exchange that observes the value `i` the producer released. That
  acquire **synchronizes-with** the producer's release, so every write the
  producer made to `buffers[i]` *happens-before* the consumer reads it.
* Therefore the consumer can never observe a half-written buffer (no tearing)
  and never an index that aliases the producer's live write slot.

**Verification.** `tests/test_triple_buffer.cpp` runs a writer publishing
200,000 monotonically-versioned snapshots in a tight loop (rebuilding the
payload from scratch each time) against a reader that asserts, on every
observed snapshot, that an embedded checksum matches the payload it guards and
that versions never go backwards. It passes under both ASan/UBSan (`dev`) and
ThreadSanitizer (`tsan`). `tests/test_geometry_engine.cpp` exercises the same
handoff plus the MPSC queue end-to-end with multiple concurrent producers.

## Geometry kernel strategy

Musa CAD owns its data model and the `IGeometryKernel` interface. The native
`NativeKernel2D` backend uses Musa CAD types and the `GeometryStore`; no third-party
geometry kernel is required.

The interface provides four operations:

- `tessellate`: approximate an entity as a polyline for rendering and geometry queries.
- `closest_point`: find a point on an entity, including OSNAP nearest.
- `intersect`: find intersections between entities for snapping and geometry operations.
- `offset`: produce an offset entity for the OFFSET command, including its gap mode.

The interface is defined in `include/musacad/core/geometry_kernel.hpp`. Public
core headers are checked by `tests/test_header_hygiene.cpp` and
`tests/header_scan.cmake`. The interface is an implementation boundary for the
2D engine, not a commitment to a future 3D product.

## Data-oriented storage

Geometry lives in contiguous Structure-of-Arrays `std::vector` storage indexed
by generational handles, not scattered polymorphic objects. Each primitive kind
(`Point`, `Line`, `Polyline`, `Circle`, `Arc`, `Spline`) has its own
`GenerationalArena<T>`; variable-length primitives (polyline, spline) store an
`(offset, count)` view into a shared vertex pool. _(core, Phase 2)_

A slot's generation encodes liveness by **parity**: even = free, odd = live.
Inserting bumps it to odd (reusing a free-list slot when available); erasing
bumps it to even and returns the index to the free list. A handle is valid only
while its stored odd generation matches the slot, so erasing one entity never
invalidates handles to others, and a reused index is detectably distinct from
the stale handle that previously held it. Batch consumers iterate the raw span
and skip dead slots via `alive(i)`. No virtual dispatch is used on these paths.

Historical insertion benchmark (release build): **~32 ns/line**, i.e. 1,000,000
lines in ~32 ms.

### Object handles

Every object has a **handle** (64 bits, shown as hexadecimal, as AutoCAD's): a number of its own in
the drawing, unlike `EntityHandle`, which is a slot in an arena and changes when the drawing is
opened or an object is replaced.

* **Where it lives.** Not in the objects: `EntityProps` stays 16 bytes and `LineData` 48. The store
  keeps the handles beside the arenas, one `uint64` for each slot of each kind
  (`GeometryStore::handle_of`). Outside the arenas the handle travels in `ObjectProps`
  (`EntityProps` plus `handle`), which the Add\* commands, `Document` records and so the capture
  that undo, edits and the clipboard use all carry. An edit removes the object and makes it again
  from the capture, so MOVE, grips and PROPERTIES keep the handle.
* **Given by the store.** Each `add_*` ends in `entered()`, which gives the object the handle it
  was meant to have (`give_next_handle`, set by `add_command_to_store` from the command and by
  `populate_store` from the file) or, when it has none or another object has it already, the next
  one from the seed (HANDSEED). The seed only goes up, so an erased object's handle is never used
  again. Copies (`as_new_object`, paste, a block made from objects, a part made by EXPLODE) start
  with none.
* **Undo.** The history item of a creation remembers the handle (`Item::object`) and
  `recreate_indexed` gives it back, so undo and redo of anything keep it.
* **Lookup.** `find_handle(h)` goes through a table indexed by the handle number (8 bytes a number;
  they are given out in order, so it is nearly full) with a map for a number far above the count of
  objects. The objects of block definitions are not in the arenas: `BlockContent::handles` holds
  theirs, a list for each list of objects, and `find_block_object(h)` searches them.
* **Files.** `.musa` v55 has `HANDSEED` and, for each list of objects, a `HANDLES` record of
  differences (about 3 bytes an object). Older files have none and the objects get theirs when the
  drawing is read into the store. DXF writes the handle as group 5 and reads it back, with `$HANDSEED`;
  the writer gives its table records and helper objects numbers that no object has, and an object whose
  handle is a second use, or one of its dictionaries', gets a new one in the file.
* **Not handles:** `EntityProps::field_id` (16 bits, given on demand to the objects that fields,
  constraints and dynamic blocks refer to) is a separate number and stays. ATTOUT and ATTIN name a block
  reference by its handle (`'2A`, as AutoCAD writes it).

### Blocks: definition table + INSERT references (Phase 28)

A **block definition** is a named, self-contained collection of geometry held in a
block-definition table on the store (parallel to the layer table) — deliberately
**outside** the model-space arenas, so a definition never appears in the snapshot, pick,
or `all_live` on its own. Model space holds lightweight **`InsertData`** entities (their
own arena + generational handle, like every other kind): a definition index + a transform
(insertion point, X/Y scale, rotation). 10 instances of a block are 10 small inserts, not
10 geometry copies.

An insert's drawable geometry is **resolved at snapshot from definition × transform, never
baked** (the same parametric, derived-not-baked rule as dimensions, Ph16/23). One function —
`resolve_insert` (`block_resolve.cpp`) — produces the world-space segments, composing
`translate · rotate · scale`; nested inserts compose `parent × child` with a depth guard
(cap 16) against cyclic definitions. That single path feeds **every** consumer — the render
snapshot, entity bounds (AABB / window-select / zoom-extents), the kernel's `tessellate`
(window/crossing/hover) and `closest_point` (pick) — so the displayed, picked, and bounded
geometry can never diverge. Inserts emit into the existing colour/lineweight line batches,
so N identical instances add vertices but **no extra draw calls**.

Like dimensions, an insert resolves to **disjoint segment pairs** (each primitive its own
run, no phantom connectors); `closest_point` and the window/hover consumers step those
pairs. Clicking anywhere on the instance's geometry selects the **whole insert** (one
handle), and move/erase/copy act on the instance's transform — the shared definition is
untouched.

**Dynamic blocks** keep this one path. A definition carries its parameters and actions
(`DynamicBlock`, `dynamic_block.hpp`), which name the block's objects by
`EntityProps::field_id`. A reference with values of its own points at an anonymous
definition (`*U...`) made by `evaluate_dynamic` from the dynamic one; `dynamic_of` and
`dynamic_values` on it say which block and which values. So drawing, picking, bounds,
EXPLODE and DXF need nothing new, a second reference with the same values shares the
definition, and undo restores the reference's block index. When the dynamic block is
changed, its anonymous ones are made again. Native **v52** stores all of this in
`DYNPARAMETER`, `DYNSTATE`, `DYNACTION` and `DYNVALUES` records inside the `BLOCKDEF`. An
associative array is a block like that too, with a `DYNARRAY` record.

Regions and centre marks are references of anonymous blocks as well. A region's block holds
its boundary as closed polylines (`BLOCKREGION`); the exact booleans of lines and arcs are in
`region.cpp`, apart from the drawing. A centre mark's block holds its lines and what it was
drawn from (`BLOCKCENTER`), and `follow_center_objects` makes it again after a command that
changed that circle, arc or pair of lines.

### Text: two render paths behind one layout (Phase 29)

Text has **two coexisting geometry sources**, selected per entity by a font reference:

- **Stroke font** ("Standard", index 0) → **LINE** geometry through the line pipeline.
  The built-in single-stroke CAD font; the default and the fallback. Qt-free.
- **TrueType/OpenType** faces → **FILLED triangles** through the Phase-14 fill pipeline.
  Glyph outlines come from Qt (`QRawFont`/`QPainterPath`), triangulated (ear-clip) once
  per glyph and cached at unit em; N glyphs of one colour batch into **one draw call**.

Only the **per-glyph geometry source** differs — wrap, attachment, line-spacing,
justification, and rotation are **one shared layout** (`layout_mtext`), and the width
metric is shared too (stroke `text_width` vs the face's advance), so layout, bounds, and
pick never diverge from what is drawn. Glyphs are **generated at snapshot from (font,
string, height), never baked** (the same derived-not-baked rule as dimensions/blocks):
switching font or editing text re-generates next snapshot.

Core stays **Qt-free behind an interface**: `IFontEngine` (mirrors `IGeometryKernel`) is
implemented by `QtFontEngine` in the UI layer and injected via the store
(`store.font_engine()`), so the snapshot, entity bounds, pick, and grips all reach the
same metrics. Font **enumeration** runs once on the UI thread (`QFontDatabase`); glyph
**outline extraction** runs lazily on the geometry thread on a cache miss (CPU-only,
mutex-guarded, safe off the GUI thread); steady state is Qt-free cache lookups.

A text entity stores a **font-table index** (`std::uint16_t`, 0 = stroke) — compact, no
inline string on the hot path. **Import substitution**: a `*.shx` reference (single-stroke
CAD shape fonts: `txt`, `simplex`, `romans`, `isocp`, …) renders with the built-in
single-stroke font — its faithful match (a filled TTF looks wrong) — while a TTF/OTF family
name (or `*.ttf`) resolves to that installed face (or a Liberation/DejaVu equivalent), drawn
as filled glyphs. An unresolved name falls back to the stroke font; nothing is ever blank.
True SHX *binary* parsing is staged.

Glyph fill geometry is produced by a **scanline rasterizer-into-triangles** (even-odd spans
at fine horizontal bands → quads), which is robust to any number of counters/holes — no
ear-clipping corner cases. The triangles are cached per (face, glyph) at unit em.

### Text control codes: render-time substitution (derived-not-baked)

AutoCAD control codes (`%%d`→°, `%%p`→±, `%%c`→⌀, `%%%`→`%`, `%%nnn`→Latin-1 char, the
`%%o`/`%%u` over/under-line toggles, and the MTEXT `\U+XXXX` Unicode escape) are expanded
by **one function**, `core::text::substitute_text_codes`, **at render/layout/measure time** —
the entity keeps the **raw** string (the same derived-not-baked rule as dimensions/blocks).
So editing re-shows `%%c50`, and native + DXF round-trip the codes byte-for-byte (DXF import
no longer bakes them — `strip_mtext` even preserves `\U+`). The pass returns the visible
UTF-8 string plus the over/under-line runs; it is called at the three "raw string → layout"
seams — `text_advance` (single-line measure), `layout_mtext` (paragraph measure+emit), and
the single-line `text::text_run_geometry` (which the snapshot's `emit_text_run` and TXTEXP
both call; TXTEXP asks it for an outline face's closed rings, `IFontEngine::glyph_outlines`,
instead of triangles) — so measurement, bounds, and glyphs never diverge.
Over/underline are drawn as a horizontal stroke spanning each toggled run (single-line
today; the symbol codes work in both TEXT and MTEXT). The stroke font carries °, ±, ⌀ as
glyphs (Ø typed in and AutoCAD's `\U+2205` draw the same ⌀, and the zero is an unslashed oval
narrower than the O, so it never reads as ⌀); a TTF face supplies them when selected.

### Leader / MLeader labels are text-family (no new family)

`family_of` already groups `Text`, `MText`, `Leader`, and `MLeader` into
`EntityFamily::Text`, so MATCHPROP's family gate already lets label properties travel across
the whole text family. Exposing them in the PR registry was therefore **not** a new family —
it was broadening the descriptors' `applies` predicate (`is_text_family` = the four kinds;
`is_paragraph` = the MTextBlock-bearing MText + MLeader) and letting the existing
`requires`-based accessors reach the label fields (`get_height` gained an `x.text_height`
branch for the flat LEADER). The one structural change: `AddMLeaderCommand` gained a
top-level `font` **name** (it previously carried only the resolved `block.font` index),
captured/applied/clipboard-remapped exactly like MTEXT, so the font descriptor and MATCHPROP
read/write it as a name. A separate `MLeaderFamily` was explicitly **rejected** — it would
have broken the existing TEXT↔MLeader matching.

The **leader arrow** is governed by the leader's referenced dimstyle, so per-leader
editability reuses the dimension **override** machinery rather than new storage primitives:
`LeaderData`/`MLeaderData` gained a `DimOverrides` field (only the arrow bits are meaningful;
they are annotation entities, not hot like Line/Circle, so the ~40 B is inline like
`DimData`). The render resolves `apply_dim_overrides(dimstyle, leader.overrides)` at the
arrowhead (override-first-else-style). The PR descriptors `LeaderArrowType`/`LeaderArrowSize`
(group "Leader") reuse the *same* read/write lambdas as the dimension arrow descriptors — the
`requires`-based `get_dim_ov`/`with_dim_ov`/`get_dim_style` accessors work once the leader
commands carry `overrides` + a resolved `dim_style` snapshot (for the ByStyle display). They
match `leader↔leader` under `MatchSlot::Text` (leaders are text-family). Native bumps to v13
(the override block is appended to LEADER/MLEADER records, detected by token count, older
files ⇒ ByStyle); DXF is effective-value-only for the override, the same documented gap as
dimension overrides.

The leader **label colour** is a fourth descriptor (`LeaderTextColor`) on the same override
field — `DimOverrides::kTextColor` already exists and the v13 block already serialises all
three element colours, and the render already does `text_c = s.text_color.resolve(r.color)`
after `apply_dim_overrides`. So it needed *only* the descriptor (reusing the `DimTextColor`
read/write lambdas): no data-model, render, or persistence change. ByStyle ⇒ the leader's
entity colour; an override colours the label independently of the leader line + arrow (which
follow the General colour).

### Stroke-text quality: on-screen weight, real lowercase, edge AA (Phase 31)

Single-stroke text stays the engineering default ("Standard"); three changes make it look
professional **on screen** without changing what reaches paper:

- **Screen-only text weight (one render path, a policy parameter).** Stroke text carries no
  real lineweight (it is emitted at `lineweight = 0`), so it used to draw as a 1 px hairline
  that read as "dull" — sub-pixel thin on HiDPI. The snapshot now tags those batches with
  `ColorBatch::is_text` (derived at build, not baked, not in the checksum; only ever set on
  `line_batches` — filled TTF lives in `fill_batches`). The **viewport** renderer draws
  `is_text` batches at a ~0.5 mm-equivalent screen weight (`kTextScreenWeightHmm`) through
  the *same* thick-line pipeline — no second code path, no extra geometry. That weight is a
  **cap**: each text batch carries its quantised cap height (`ColorBatch::text_height`, keyed
  into the batch), and the renderer tapers the stroke to a fraction of the glyph's *on-screen*
  height (`text_height × camera.scale()`), floored at a 1 px hairline — so tiny title-block
  fields read crisp instead of blocky while title-size text keeps full presence. The
  **plot** path is a separate route (QPainter) that ignores `is_text` and honours the entity's
  resolved lineweight, so the on-screen polish **never reaches paper**. This is the "same
  entity, two render contexts" pattern (cf. screen vs plot lineweight).

  **Correction (issue #19).** Stroke text originally entered `line_batches` with
  `lineweight = 0`, so `paint_plot`'s `b.lineweight > 0` rule left *every* glyph cosmetic:
  text set to 0.50 mm printed as a hairline, while a LINE at the same weight printed
  correctly. Dimension text and notes were unreadable on A4 fabrication sheets. The batches
  now carry the entity's **resolved** weight (ByLayer applied), exactly like any other
  stroked geometry. The viewport is untouched by that change *by construction* — it ignores
  `lineweight` for `is_text` batches and computes its own screen weight — so the two
  contexts stay independent, which is what made the fix a one-line-per-site change rather
  than a renderer rework. Verified by pixel-measuring a plotted ladder: ink per scanline
  goes 27 / 62 / 120 / 247 for weights 0 / 0.25 / 0.50 / 1.00 mm, and the LINE references
  measure exactly 2 / 4 / 8 px at 200 DPI.
- **Real lowercase.** The built-in stroke font (`core::text::stroke_font`) gained true
  lowercase a–z (simplex/Hershey-class, hand-authored on the existing 6×8 cell with proper
  ascenders/x-height/descenders), replacing the Phase-13 small-caps fallback (kept only as a
  defensive path for a missing glyph). The font stays **monospace** (one shared advance), so
  `text_width`, layout, bounds, and pick are unchanged. SHX→stroke substitution still routes
  here, so every imported `*.shx` drawing benefits automatically; the plot shows the improved
  letterforms too (ink *weight* unchanged — a font-quality improvement, not a weight change).
- **Antialiased edges.** `thickline.frag` replaced its hard `discard` with an analytic ~1 px
  coverage feather (interior stays fully opaque; only the capsule boundary fades), and the GL
  backend enables standard alpha blending. The Phase-16B round caps/joins are preserved. This
  applies to all thick-line geometry, not just text; all theme colours are opaque so interiors
  are unaffected. The plot path is QPainter and unaffected.

## Rendering (Phase 3)

### GPU backend: OpenGL 4.1 Core, behind a backend-agnostic seam

The renderer talks only to a small RAII abstraction — `GpuDevice`, `GpuBuffer`,
`GpuPipeline`, `GpuCommandBuffer`, `GpuRenderTarget` (the public
`include/musacad/render/gpu/` headers, free of any GL/Qt type). The only backend
uses OpenGL 4.1 Core bind-based APIs, implemented privately under
`src/render/gl/`.

Why OpenGL rather than Vulkan, here and now:
* It runs and is **measurable in this environment** — a real GL 4.6 context
  (Intel UHD 630 / Mesa, and NVIDIA via EGL) is available; Vulkan exposes no
  usable device here and the SPIR-V toolchain (`glslc`) is absent.
* Qt supplies the window surface and the GL function loader
  (`QOpenGLFunctions_4_1_Core`), so there is **no GLAD/GLEW/Vulkan-SDK
  dependency** — the project stays clone-and-build clean.
* OpenGL 4.1 Core and GLSL 410 also run on macOS. The RAII resource model
  remains behind the same interface: buffer uploads use `GL_COPY_WRITE_BUFFER`,
  vertex bindings use per-attribute pointers/divisors, and texture/framebuffer
  allocation restores the bindings it changes. Streaming buffers still orphan
  their storage, and camera-only frames still upload zero scene bytes.

Tradeoff: GL keeps implicit global state; we contain it in the RAII wrappers and
an immediate-mode `GpuCommandBuffer` (the GL backend issues calls as recorded
with the context current; a Vulkan backend would defer them — the begin/record/
submit shape supports both).

### Render thread and the snapshot

`ViewportWindow` (a `QWindow`) uses a dedicated render thread (`std::jthread`)
on Linux and Windows. macOS uses a GUI-thread timer: Cocoa requires OpenGL view
attachment, drawable updates and teardown on the main thread. Both use the same
render-session/frame implementation and keep geometry computation on its worker.
A session owns its GL context and releases its resources with that context current,
using an offscreen surface if the native window has been destroyed.

Each frame it consumes the latest snapshot
from the existing `GeometryEngine` triple buffer (lock-free; **no second handoff
path**) and draws it. It never touches the `GeometryStore`. Camera input is
handled on the GUI thread and shared under a small lock; the `Camera2D`
transform is pure CPU, so pan/zoom never involve the geometry thread.

### Input latency: frame pacing (late latching)

The Linux/Windows render worker uses the following pacing. The macOS GUI timer
runs at the screen refresh interval without sleeping inside the event loop.

With vsync, a frame rendered the moment the previous one was handed to the display
carries input that is a whole refresh old by the time it is scanned out. Rendering takes
about a millisecond, so the render loop instead **sleeps until just before the next
refresh, then samples** the cursor, overlay and snapshot and renders. Measured with the
`MUSACAD_STRETCH_SHOT` harness under `MUSACAD_TIMING` (a realistic 8 ms-spaced sweep):
input→present fell from ~22 ms to ~10 ms average, with no slipped frames.

Two facts make it work and are worth knowing. First, **where the display throttle
sits differs by driver**: NVIDIA blocks in `swapBuffers`, Mesa returns at once and
blocks on the next frame's first back-buffer write — which, left alone, lands *after*
the cursor was sampled and silently adds a refresh to every frame's input age. The loop
therefore acquires the back buffer deliberately right after the swap (a one-pixel
scissored clear), so whichever call blocks, the loop is pinned to the refresh before it
samples. Second, the wait is **derived, not assumed**: from the measured refresh interval
and a decaying maximum of the measured render time, with a margin that widens itself
whenever a frame is found to have slipped (a missed refresh costs a whole period, so the
margin errs wide), and it is applied only while vsync is demonstrably pacing the loop, so
an uncapped or offscreen context is never delayed. `MUSACAD_NO_PACING=1` disables it
for A/B measurement.

Per-frame **stream buffers** (grid, overlay, rubber band) are respecified on upload
rather than written with `BufferSubData`: they are rewritten every frame while the GPU
may still be reading the previous contents, and an in-place write would make the driver
stall this thread until that read finished. Scene buffers change rarely and keep the
in-place update, so the "zero scene bytes uploaded across camera frames" invariant is
untouched.

Two more per-move costs were found by measuring one state at a time. The on-canvas
sub-prompt cell was re-walking the font engine for every glyph of a 50-character prompt
on every mouse move; laid-out glyph runs and advances are now cached per (face, height,
text) and the per-move work is a translate of cached vertices. And the finished overlay
(tens of thousands of glyph vertices during a prompt) was deep-copied by the render thread
every frame; it is now published as an immutable shared object that the render thread
references. Note that the `dev` preset is Debug with AddressSanitizer: it is 10–50× slower
on exactly these tight loops, so latency judgements must be made on the `release` preset
(the capture harness prints per-state input cost under `MUSACAD_TIMING` for both).

The other half of latency is the platform: on a Wayland session the AppImage now runs
**natively** (the Wayland platform plugins are bundled) instead of through XWayland,
which removes one compositor hop — a display refresh — from every frame.

### Instanced drawing

Lines and points are drawn **instanced**: one instance per primitive, with
per-instance attributes (a `vec4` segment, or a `vec2` point) sourced from
snapshot-derived buffers; base geometry comes from `gl_VertexID`. The entire
scene — grid (minor+major), all lines, all points, and the overlay — draws in
**~4 draw calls regardless of primitive count**. Scene instance buffers are
re-uploaded only when the snapshot **version** changes, so pan/zoom upload zero
scene bytes.

### Live-geometry snapshot (constraint A)

`build_render_snapshot` (in `core/`) visits only live arena slots and their live
`(offset,count)` vertex views, so deleted polylines/splines leave no residue
even though the vertex pools are append-only. Verified at the data level
(`test_scene_snapshot.cpp`) and through the real renderer
(`tests/render_offscreen.cpp`): adding then deleting 50k polylines returns the
uploaded instance count to baseline.

### Historical rendering benchmark

Offscreen render of a **1,000,000-line** scene on the Intel UHD 630 (Mesa),
1280×720, no vsync: **4 draw calls**, **~2.1–2.4 ms/frame (≈420–470 FPS)**, and
**0 bytes** of scene re-upload across 300 pan/zoom frames (constraint B). The
onscreen app runs the render thread against the live Wayland compositor; its
sustained on-screen FPS is vsync-limited and not separately benchmarked here.
The shader build step embeds GLSL into a generated header at configure/build
time (`cmake/EmbedShaders.cmake`) — a clean build needs no manual shader step.

## Command line & input (Phase 4)

### Pipeline and the threading boundary

```
 keystrokes ─▶ CommandLineWidget ─▶ CommandProcessor ─▶ ICommand state machine
   (UI thread)                          │ emits core::Command
                                        ▼
                              UI→geometry MPSC queue ─▶ GeometryEngine (geometry thread)
                                        │ applies + records undo
                                        ▼
                              RenderSnapshot (triple buffer) ─▶ render thread
```

Everything left of the queue runs on the UI thread; the **only** thing crossing
to the geometry thread is a `core::Command` message on the existing MPSC queue.
The UI thread never reads or mutates the `GeometryStore`. The live
world-coordinate readout in the status bar uses the render/UI-side `Camera2D`
transform (`screen_to_world`) — no geometry round-trip. `ZOOM` likewise drives
the viewport camera (extents uses the snapshot's `bounds_*`), never the geometry
thread.

### Parser is data; behaviour is a state machine

`CommandRegistry` is a pure alias→factory table (`command_registry.cpp`); adding
a command is one `register_command({...}, factory)` row. Each command
(`LineCommand`, `CircleCommand`, …) is its own small `ICommand` state machine
that prompts, parses input, and emits messages. Parsing and command behaviour
never share a switch. Coordinate parsing (`coordinate.cpp`) handles absolute
`x,y`, relative `@dx,dy`, and polar `@dist<angle`; malformed input is echoed and
re-prompted rather than aborting the command.

### Undo model (geometry thread)

Undo lives entirely on the geometry thread, which owns the store — there is no
UI-side shadow geometry. The engine keeps an **op log**: each entity-creating
command pushes a `Created` op (the handle to remove on undo); `ERASE` pushes
`Erased` ops capturing an `Add*` command that recreates the geometry. Every op
carries the `group` id of the command-line invocation that produced it (all
segments of one `LINE` share a group).

* Command-line `U` → `UndoLastGroupCommand`: pops the whole most-recent group
  (undoes an entire `LINE`/`CIRCLE`/`ERASE` invocation).
* In-command `[Undo]` → `UndoLastOpCommand`: pops a single op (e.g. the last
  `LINE` segment while still drawing).

Undo of a creation removes the entity; undo of an erase re-adds it (with a fresh
handle). This is intentionally the smallest undo that covers the Phase-4
commands — no general transaction system. Limitation: an entity restored by
undoing an erase is not re-tracked for `ERASE Last`/group undo (acceptable for
the current command set).

## UI frame, snapping & shortcuts (Phase 5)

### One spatial index, two consumers

`SpatialGrid` (`core/spatial_grid.*`) is a uniform grid bucketing entity AABBs.
It is built and maintained **geometry-side** by the `GeometryEngine` in lockstep
with the store and undo/redo: `create_indexed` inserts, `remove_indexed` removes,
and undo/redo recreate or remove through the same paths, so the index always
matches live geometry. It is the single proximity structure feeding **both** the
OSNAP engine and ERASE cursor-pick (`pick_nearest`). The store insert baseline is
unchanged (~32–35 ns/line); index maintenance adds ~230 ns/entity (engine-side,
hash-bucketed) — a uniform grid with a fixed cell size, adaptive sizing left as a
future optimization.

### Snapping rides the existing snapshot (constraint A)

There is **no synchronous per-move geometry query and no second handoff**. The
cursor reaches the geometry thread as a coalesced, non-blocking `SetCursorCommand`
on the existing MPSC queue (mouse-move floods collapse into one rebuild). The
geometry thread computes the best snap (`compute_snap`: index query → exact
endpoint/midpoint/center/intersection/nearest tests, priority-ordered) and writes
it into the **existing `RenderSnapshot`** (`has_snap`/`snap_point`/`snap_type`),
which the render thread already consumes lock-free. To keep cursor-only updates
cheap, the engine caches the tessellated geometry payload and rebuilds it only
when geometry changes (`geom_dirty_`); cursor frames copy the cache and refresh
only the marker.

Crosshairs are **pure render-side**: the raw cursor is shared GUI→render via
atomics and drawn every frame in screen space, so they stay smooth regardless of
snap load or scene size. The whole interaction layer adds a bounded **2 draw
calls** (crosshair + one marker): 4 for the scene, 6 with aids — never
per-primitive.

### Redo (constraint C)

The Phase-4 op log became symmetric undo/redo **group** stacks. Each command-line
invocation is one group of `Item{recreate-command, live-handle}`; a *create*
group's undo removes and redo recreates, an *erase* group's undo recreates and
redo removes. A new edit clears the redo stack. This is the smallest extension
that redoes the existing commands — not a general transaction system. `Ctrl+Z`
→ `UndoLastGroupCommand`, `Ctrl+Y` → `RedoLastGroupCommand`.

### Drawing aids and shortcuts

Ortho (H/V) and polar (45° increments) constrain *free cursor picks* only (typed
coordinates stay exact), resolved UI-side in `CommandProcessor::pick_point` — an
active OSNAP point overrides them. Grid snap rounds free picks to the grid.
Function keys toggle modes app-wide: **F3** OSNAP, **F7** grid, **F8** ortho,
**F9** snap, **F10** polar; the status bar reflects each. ERASE accepts cursor
picks (`ErasePickCommand` → `pick_nearest` via the shared index), closing the
Phase-4 selection gap, in addition to `Last`/`All`.

## Ribbon frame, cursor & autocomplete (Phase 6)

Presentation-only phase; no command logic changed.

* **Ribbon UI** — `RibbonBar` (Quick Access Toolbar + tab bar + stacked pages)
  and `RibbonPanel` (labelled icon+label button groups) replace the flat
  toolbar. The frame is set as the `QMainWindow` menu widget; the central widget
  stacks file tabs / viewport / layout tabs. Every ribbon button calls an
  **existing** command (`processor_->submit_line("L")`, `undo()/redo()`,
  `viewport_->zoom_extents()`); unbacked slots (Move/Copy/Trim/Layers/Dim…) are
  **disabled placeholders**. Status-bar mode toggles are `QToolButton`s bound to
  the F3/F7/F8/F9/F10 actions. All styling lives in one place
  (`theme.cpp::dark_theme_qss()`) plus object names — swappable, nothing
  hardcoded per widget. (Phase A below makes the command buttons registry-driven.)
* **AutoCAD cursor** — the render-side crosshair gained a center **pick-box**;
  it remains pure render-side (cursor atomics → drawn every frame), zero-lag, and
  folds into the existing single crosshair draw call (viewport stays at 4 scene /
  6 with aids).
* **Command autocomplete** — `CommandRegistry::suggest(prefix)` matches the
  prefix against aliases **and** full names, driven entirely by the existing
  alias table (single source of command truth). The command-line widget shows a
  dropdown while idle; Down/Tab and Up navigate, Esc closes, Enter runs the typed
  command if complete else accepts the highlighted suggestion, and empty-line
  Enter still repeats the last command. A `set_enter_picks_first()` flag switches
  to "Enter always picks the highlighted suggestion".

## Registry-driven ribbon icons + tooltips (Ribbon Phase A)

The command **registry is the single source of presentation truth**: each
`register_command(aliases, factory, icon, description)` row now carries the SVG icon
path and a one-line description (both **required** parameters, so a new command can't be
added without them). `CommandRegistry::find(alias)` returns a `CommandInfo
{name, primary_alias, icon, description}`; `CommandSuggestion` also carries the
description (a richer autocomplete dropdown is then a near-free follow-up).

* **The ribbon reads the registry** — `add_cmd(panel, label, alias)` pulls the icon +
  tooltip from `processor_->registry().find(alias)`; there is no ribbon-side per-command
  table. A command button's tooltip is rich text: `<b>NAME (ALIAS)</b><br>description`
  (the alias shown only when it differs from the name). Adding a future command's icon +
  description in its registration row is sufficient — no separate "wire it into the
  ribbon" step. Non-command buttons (file ops, zoom, layer manager, …) set their icon by
  asset path directly, since they aren't registry commands.
* **Icons are Musa-authored SVGs** under `assets/ribbon/*.svg`, 24×24, 1.7 wide lines in
  `currentColor`, with what the command does in the brand teal `#0bd1b5` — hand-drawn as part of this LGPL codebase, **not**
  a third-party icon set (no new dependency / license inventory entry). They are compiled
  into the binary via `assets/ribbon/ribbon.qrc` (AUTORCC, like `branding.qrc`).
* **Loading** — `command_icons.cpp::ribbon_icon("assets/ribbon/x.svg")` resolves the asset
  to the Qt resource `:/ribbon/x.svg`, bakes `currentColor`→the theme grey, and rasterises
  it crisply via the **qsvg image plugin** (the same plugin the branding logo uses — no
  `Qt6::Svg` link needed). Results are cached by path; an empty/missing/invalid asset falls
  back to the generic placeholder square (`make_icon`), so the ribbon degrades gracefully.
* **One icon, one tool** — `MUSACAD_SELFTEST=ribbonorder` fails when two tools of a tab have the
  same picture, and names them.
* **Status bar** — `make_mode_action` gained a description, giving the OSNAP/GRID/ORTHO/
  SNAP/POLAR/DYN toggles the same `<b>NAME (Fn)</b><br>description` tooltips.

### Progressive panel collapse + contextual tabs (Ribbon Phase B)

* **Three panel states.** `RibbonPanel` re-renders itself in `PanelState::{Full, Compact,
  Collapsed}`. FULL = all buttons large (icon + label); COMPACT = `RibbonTier::Primary`
  buttons stay large, `Secondary` shrink to icon-only; COLLAPSED = the whole panel folds to
  one fly-out `QToolButton` (its representative icon + title) whose click pops out the full
  panel in a child `QFrame` inline below the tab strip (captureable + click-outside dismiss
  via an event filter; dropdowns inside still work). Each button registers a **tier**, each
  panel a **priority** (higher = collapses last) + a representative icon -- all passed at
  registration (`add_panel(page, title, priority)`, `add_button(..., tier)`), so the layout
  reads from data, no collapse-side table. Priorities: Draw 100, Modify 95, Annotation 60,
  Layers 55, File 50, Properties 40, other-tab panels 20.
* **One layout algorithm (synchronous, force-settled).** `RibbonBar::relayout_page` (run from
  `resizeEvent`/show/tab-change via a coalesced `schedule_relayout`, which defers ONE tick only so
  the resized scroll-viewport width is valid) does the whole collapse in a single synchronous pass:
  reset every panel to FULL, then `while (page->sizeHint().width() > viewport)` collapse exactly one
  panel — lowest priority first, FULL→COMPACT across panels then COMPACT→COLLAPSED — re-measuring
  after each step. The horizontal **scroll bar** is the final fallback when even all-collapsed
  overflows. Only the active page lays out (others on show). **Why it must force-settle, and why an
  earlier *deferred* fitter was wrong:** measuring `sizeHint()` right after `set_state()`
  under-reports the row by ~170px — a panel returning from COLLAPSED reparents its content back
  (RibbonPopout→RibbonPanel), and the restyled `QToolButton`s only recompute their sizeHint after a
  *deferred* `QEvent::Polish`. A fitter that measured on a `singleShot(0)` tick **raced** that
  Polish: when the timer won, it read the stale width, under-collapsed, and the row overflowed into
  a scroll bar that stole ~14px of height and **clipped every panel title on the first maximize**
  (a tab switch papered over it because already-FULL panels don't reparent). The race was
  machine-dependent (offscreen Xvfb happened to win the other way, hiding it). The fix:
  `RibbonPanel::force_settle()` (called at the end of every `set_state`) makes the panel's sizeHint
  accurate **in-line** — `ensurePolished()` (synchronous QSS re-resolution) + per-`QToolButton`
  `updateGeometry()` (flushes the cached sizeHint the posted StyleChange invalidated — `ensurePolished`
  alone does NOT) + `content_` layout `activate()`. So the synchronous loop always measures the true
  width (empirically 1939, never the stale ~1910/1794), independent of event-loop timing. Hardening:
  an `in_fit_` re-entrancy latch (an `activate()`-induced resize can't re-enter), an RAII guard that
  re-enables `setUpdatesEnabled` on every exit path, and a one-shot ground-truth re-check
  (`did_recheck_`, gated by `fit_generation_`, skipped when all-collapsed) as a defensive net that in
  practice never fires. `RibbonBar::active_page_fits()` is the test hook (harness kinds 16/17 assert
  it). The tab bar's base line is off (`setDrawBase(false)`). The app launches **maximized**
  (`main.cpp` `showMaximized()`, gated off for the capture harness which sets its own geometry).
* **Styling (theme.cpp).** `QToolTip` is themed dark (the default pale-yellow tip was
  unreadable). Split/dropdown buttons use a small chevron (`:/ribbon/chevron-down.svg`) at
  the bottom-right via the `::menu-button`/`::menu-arrow`/`::menu-indicator` subcontrols,
  instead of Qt's default full-height sunken menu-button strip.
* **Contextual tabs.** `add_contextual_tab(title, accent, predicate)` builds a page that
  lives permanently in the stack but whose **tab** is shown/hidden by `update_contextual`,
  called from the 100ms selection poll (`sync_ribbon_context`, reusing the PR's signal --
  no new selection callback). Predicates take a plain-int `RibbonSel{count, mixed,
  kind_plus1, family_plus1}` (built in MainWindow with `core::family_of`, keeping RibbonBar
  core-agnostic). The three editors: **Hatch** (family Hatch), **Text** (family Text, so
  TEXT+MTEXT both match), **Block** (a single Insert). Multi-selection is **all-or-none**
  via `family_plus1`/single-kind (`SelectionSummary` gained `family_plus1`); a mixed
  selection shows none. A newly matched tab **auto-activates**; when the active contextual
  tab disappears the ribbon returns to the last fixed tab (Home). **Tab↔page indices are
  decoupled** through `tabData` (the page index), so contextual tabs add/remove without
  desyncing the stable pages. Accent: a `QTabBar` subclass paints a coloured top stripe per
  contextual tab (visible even when selected, where QSS `:selected` would override
  `setTabTextColor`). Order: contextual tabs always append after the fixed tabs; multiple
  may show at once (one per matched predicate), though the predicates here are mutually
  exclusive so it's one at a time in practice.
* **Dropdown grouping + overflow.** `RibbonPanel::add_dropdown(icon, label, menu, split)` adds
  an AutoCAD-style button with a dropdown of related commands -- `split` true = a split
  button (main click runs the primary, the arrow opens the menu), false = the whole button
  opens it. The Home tab groups families this way: Annotation collapses to **Text ▼ /
  Dimension ▼ / Leader ▼**, Modify to **Trim ▼ (Trim/Extend)** and **Fillet ▼
  (Fillet/Chamfer/Join)**, File to **Import ▼ / Export ▼**. (NB: a dropdown's QMenu must NOT
  be `setParent()`-ed into the button -- that strips its `Qt::Popup` flag and the menu
  renders inline; `setMenu()` alone links it while it stays the MainWindow's child.) Each
  ribbon page is wrapped in a **horizontal `QScrollArea`** and panels carry a `Minimum` size
  policy, so when the window is too narrow the row scrolls instead of compressing buttons
  until their labels overlap. (Full AutoCAD-style panel *collapse* -- a panel becoming a
  single fly-out button when space is tight -- is a further Phase B step.)

The threading invariants are unchanged: the UI thread still never touches the
store, commands still cross only via the MPSC queue, and the crosshair/pick-box
need no geometry round-trip. See [COMMANDS.md](COMMANDS.md) for the living
command roadmap.

## Live preview, selection & modify (Phase 7)

### Transient overlays are render-side, never real geometry

The command preview (rubber-band) and the selection rubber-band rectangle are
**transient render-side visuals**, composed on the UI thread from the active
command's `PreviewSpec` + the live (constrained) cursor and handed to the
renderer in a mutex-shared `RenderOverlay` -- the same UI->render pattern as the
camera and crosshair. They never create entities, never touch the store, op-log,
undo stack, or spatial index, and involve no synchronous per-move geometry
query. A draw commits exactly once, on the click, via the existing command
message. (Proven by `tests/test_preview_no_mutation.cpp`: anchoring + dragging a
preview emits zero geometry commands; the commit emits exactly one.) Move/mirror
"ghosts" are drawn by the renderer applying the overlay's transform to the
snapshot's `selected_line_vertices` -- still render-side, still zero round-trip.
Previews honor ortho/polar/grid-snap by resolving the cursor through the same
`CommandProcessor::resolve_pick` the commit uses, so preview == commit.

### Selection set (geometry-side, one index)

The selection set lives on the geometry thread (it is about entities) and is
published in the snapshot as `selection` (the queryable handle set -- the clean
API for the command layer and future scripting) plus `selected_line_vertices`
(for the highlight and ghosts). Single-pick, window (fully enclosed) and crossing
(touched) tests all run against the **existing Phase-5 spatial index**; the
rectangle visual is render-side. Drag direction (left->right vs right->left)
chooses window vs crossing, per AutoCAD. The selection is pruned of stale handles
on every rebuild.

To keep cursor/selection publishes cheap, the snapshot now carries a separate
`geometry_version` that bumps only when scene geometry changes; the renderer
keys its scene re-upload on that, so cursor moves, snapping and selection changes
cost no scene re-upload (constraint B still holds: 0 bytes over 300 camera
frames, ~470 FPS on the 1M scene).

### Modify operations

MOVE/COPY/MIRROR consume the selection; OFFSET/TRIM are pick-based. The op-log
undo model was generalized so a group's items each carry a create/erase flag --
MOVE/MIRROR/TRIM (erase originals + create results) are therefore a single
undoable group. OFFSET added `IGeometryKernel::offset` (line/circle/arc/polyline)
-- the first and only caller, per the minimal-interface rule. TRIM implements the
solid subset: trimming a **line** to its nearest intersections (cutting edges =
all nearby entities, via the index); trimming arcs/circles is marked Planned in
COMMANDS.md. Modify-panel buttons that need a selection (Move/Copy/Mirror) are
disabled until one exists, driven by the published selection count.

Draw-call count stays bounded and constant (not per-primitive): 4 for the scene,
6 with crosshair+pick-box+snap-marker, up to ~10 with selection highlight +
preview + ghost + selection rectangle all active.

## Empty startup, Delete, and full OSNAP (Phase 8)

* **Empty Model space on launch** — `MainWindow` only seeds the demo/benchmark
  scene when `MUSACAD_DEMO` is set; normal launch is empty. The perf harnesses
  (`bench_insert`, `render_offscreen`) build their own scenes, so they are
  unaffected.
* **Delete erases the selection** — `Delete`/`Backspace` in the viewport (when a
  selection exists and no command is active) submit `EraseSelectionCommand`,
  which captures + removes each selected entity as one undo group (reusing the
  op-log erase path) and clears the selection. `Esc` still clears the selection
  without deleting. Context-sensitive: handled in the viewport's key handler, so
  `Delete` still edits text in the command line.
* **Full OSNAP set** — the Phase-5 engine gained Quadrant, Node, Perpendicular,
  Tangent and a Musa-extension Centroid (closed-polyline centre). Everything
  still runs geometry-side through `compute_snap` against the spatial index and
  rides the existing snapshot (`has_snap`/`snap_point`/`snap_type`); markers are
  render-side, one bounded draw call. Each type is individually toggleable via a
  running-osnap mask (`SetCursorCommand::snap_mask`, set from the OSNAP button's
  dropdown). The deferred snaps (Perpendicular, Tangent) need the active
  command's previous point, passed as `SetCursorCommand::from` from
  `CommandProcessor::active_from()`. Precedence (lower wins) is the `SnapType`
  enum value: Endpoint < Midpoint < Center < Node < Quadrant < Intersection <
  Perpendicular < Tangent < Centroid < Nearest. To keep cursor-move publishes
  cheap the renderer still gates scene upload on `geometry_version`, so snapping
  costs no scene re-upload. Measured snap cost: ~31 µs/query with all types on a
  ~4900-entity scene (one query per frame, on the geometry thread — cursor and
  crosshair stay render-side and zero-lag).

## Delete fix, snap-marker visibility & hover (Phase 9)

* **Delete-key fix (focus/routing).** Two problems. (1) The Phase-8 `Delete`
  handler lived in the viewport `QWindow::keyPressEvent`, which the embedded
  native GL child window does not reliably receive. (2) More importantly, the
  command-line `QLineEdit` holds keyboard focus by default, so a naive
  "skip Delete when a text field is focused" guard blocked the binding *always*.
  Fixed with an **application-wide event filter** (`qApp->installEventFilter` in
  `MainWindow`) catching `Delete`/`Backspace` regardless of which window has
  focus, guarded by `CommandLineWidget::is_typing()` — which is true only when the
  field is focused **and non-empty** (i.e. actively being edited). An empty, idle
  command line therefore does not block Delete-erases-selection, while a command
  being typed keeps Delete for text editing. Verified on the **real window**
  (Wayland) via `MUSACAD_SELFTEST` (posts real Delete `QKeyEvent`s): erase with
  the command line empty+focused PASS, and the typing guard PASS.
* **Snap markers** are centralized in `render_theme.hpp` (one place for all
  render colors/sizes; three documented entity states — normal `kScene`,
  hover `kHover`, selected `kSelected`). Markers are now bright lime, larger, and
  bold (overdrawn at small offsets, since core-GL line width is unreliable),
  drawn on top, keeping the distinct per-type glyphs. Still one bounded draw call.
* **Rollover (hover) highlight.** On each coalesced cursor update the geometry
  thread computes the entity under the pick-box with the **same** `pick_nearest`
  query a click uses, and publishes it in the snapshot (`hover` handle +
  `hover_line_vertices`); the renderer highlights it in the hover color beneath
  the selection highlight. It's visual only — the selection set changes only on
  click — and a selected entity is not also hover-highlighted. Same
  snapshot-based, render-side, no-extra-handoff pattern as snap candidates. The
  pick aperture is always sent in `SetCursorCommand` (decoupled from the OSNAP
  on/off flag) so hover works with OSNAP off. Cost: hover pick ~0.7 µs/query;
  combined cursor-frame geometry-side cost (snap + hover) ~34 µs on a ~4900-entity
  scene — cursor/crosshair stay render-side and zero-lag.

## Completing the Modify suite (Phase 10)

Rotate/Scale/Array/Extend/Trim/Fillet/Chamfer, all on the existing machinery
(selection set, render-side ghost preview, op-log undo groups, spatial index).

* **Transforms.** `rotate_cmd`/`scale_cmd` join `translate_cmd`/`mirror_cmd` as
  pure Command transforms; `apply_rotate`/`apply_scale` are erase-original +
  create-result groups (like move); `apply_array_rect`/`apply_array_polar` keep
  the originals and add copies (like copy) — all one undo group. ROTATE and SCALE
  show a render-side ghost (overlay `ghost_mode` 3=rotate/4=scale with
  `ghost_param`). ARRAY is command-line driven (rows×cols×spacing, or
  centre+count+fill+rotate); the interactive dialog/preview is deferred.
* **Shared intersection primitives (built once in `NativeKernel2D`).**
  `line_line_intersection` (infinite, exact) and `line_circle_intersection`
  (infinite line ∩ circle) are the basis for every corner op; `intersect()` now
  takes an exact analytic path for line∩line, line∩circle, line∩arc (sweep-
  filtered) and falls back to tessellation only for arc∩arc and polyline/spline
  pairs. This also made OSNAP intersection ~4x cheaper. **Robust/exact:** line∩
  line, line∩circle, line∩arc. **Deferred (tessellation-approx):** arc∩arc,
  polyline/spline pairs.
* **Corner ops.** EXTEND lengthens a *line* to the nearest forward boundary
  (line/circle/arc), scanning live entities. TRIM cuts a *line* at its
  intersections with any nearby edge (now exact). FILLET joins two *lines* with a
  tangent arc (radius 0 = clean corner via trim/extend to the infinite-line
  corner); the kept side of each line is the picked side. CHAMFER bevels two
  *lines* by two distances. All reuse `line_line_intersection` + a shared
  `kept_endpoint` helper — no duplicated intersection math. **Deferred:** trimming/
  extending/filleting *arc entities* (the cutter/boundary may be a curve, but the
  entity being modified must currently be a line).

## Honest command feedback + polyline-corner Modify (Phase 10.1)

Follow-up after testing Modify on a **rectangle** (which is a single closed
polyline, not four lines):

* **The false-success bug.** Pick-based ops (Fillet/Chamfer/Extend/Trim) only
  handled `Line` entities, so they silently no-op'd on a polyline while the
  command still echoed "Filleted." The command line (UI thread) cannot see the
  engine outcome, so it was *asserting* success.
* **Honest status channel.** `RenderSnapshot` now carries a `status` string +
  `status_version`; the geometry thread's `report()` records what each op actually
  did (success or a specific reason it couldn't), published with the snapshot. The
  viewport copies it; `MainWindow`'s timer echoes each new message once to the
  command line. Pick-based commands no longer echo a guessed result — the engine
  tells the truth.
* **Polyline-corner Fillet/Chamfer.** When both picks land on the same polyline,
  the engine finds the two segments (`nearest_pl_segment`), their shared vertex
  (`shared_vertex`), and rewrites the vertex list: Chamfer replaces the corner
  with two bevel points; Fillet replaces it with a tangent arc approximated by
  vertices (our polylines are pure point lists — no arc bulges). Two-line Fillet/
  Chamfer are unchanged. **Deferred:** trimming/extending a polyline/arc *entity*
  (reported honestly), and true arc-bulge polyline fillets.
* **CHAMFER Angle method.** `CHAMFER` now offers `[Angle]` (chamfer length +
  angle, default 45°) alongside the two-distance method.
* **Verified end-to-end.** A real-window `MUSACAD_SELFTEST` (default runtime
  state — command line focused/empty) drives ARRAY and CHAMFER through the command
  line and confirms the rendered geometry changes (vertex count) **and** the
  engine's result reaches the command-line scrollback, including the honest
  "pick two adjacent edges" failure. Scale/Array were never broken (engine + GUI
  confirmed); the original report conflated them with the polyline no-op.

## Command input dialogs (Phase 11, slice 1)

AutoCAD-style parametric input, without disturbing the command pipeline.

* **Reusable `ParameterDialog`.** A `QDialog` built from a declarative
  `DialogSpec` (Number/Integer/Choice/Bool fields). A field's `group` gates its
  visibility against a controller Choice, so one dialog presents alternative
  parameter sets (e.g. ARRAY's Rectangular vs Polar). It emits `valuesChanged()`
  for a future live preview, and has programmatic setters used by the self-test.
* **No new pipeline.** A dialog only *collects parameters*; the caller submits the
  same `Command` the command-line flow would. `CommandProcessor::begin_group()`
  opens a one-shot undo group for a button/dialog-initiated command. The ARRAY
  ribbon button opens the dialog; typing `AR` still runs the command-line Q&A.
  Both end at the existing `ArrayRect`/`ArrayPolarCommand`.
* **Verified.** `MUSACAD_SELFTEST` builds the ARRAY dialog (default runtime
  state), sets fields, accepts, and confirms both Rectangular (6 instances) and
  Polar (4 instances) arrays reach the engine and grow the rendered geometry.
* **Deferred to slice 2:** live ghost preview as fields change, and dialogs for
  Rotate/Scale (value + a "pick base point" affordance).

## Persistence: native save/open + DXF (Phase 11)

Drawings become durable, via a module under `core/io/` (own `musacad::core::io`
namespace; DXF isolated in `dxf.cpp`). The serializable IR is `Document` -- a
pool-free, generation-free struct holding every entity family -- with
`document_from_store()` / `populate_store()` bridging to the SoA store.

* **Native `.musa` format.** Chosen form: a **versioned, line-oriented text**
  format (one record per line; a `MUSACAD <version>` header; `END` terminator).
  Doubles are written with `std::to_chars` and read with `std::from_chars` --
  shortest *exact* round-trip, locale-independent -- so **save → load reproduces
  the document value-for-value**. Proven by a test that builds a scene with every
  entity family, round-trips it, and asserts `Document` equality (and store →
  doc → file → doc → store equality).
* **Load = one geometry-thread op, fail-safe.** `Open`/`New` are messages handled
  on the geometry thread. A load first *parses fully into a Document*; only on
  success does the engine clear the store + grid, repopulate, rebuild the spatial
  index, and reset undo/redo/selection. **On any parse failure the store is left
  untouched** -- no partial loads. Undo after a load cannot resurrect pre-load
  geometry (history is reset).
* **DXF (AC1015 / R2000).** Export writes HEADER + TABLES (layer "0") + ENTITIES
  so the file is genuinely loadable; entities: LINE, LWPOLYLINE, CIRCLE, ARC,
  POINT (arc angles converted radians↔degrees). Import is a tolerant group-code
  parser: supported entities load; unsupported ones are **counted and named in
  the result** ("skipped 2 unsupported (HATCH, MTEXT)"), never fatal. Malformed
  input (dangling code, non-numeric code, empty) fails with the store unchanged.
  **Externally verified:** Musa's DXF export loads + renders in **LibreCAD**
  (`librecad dxf2pdf`). Deferred: SPLINE and legacy POLYLINE import.
* **Dirty tracking + feedback.** The engine sets `dirty_` on any mutating command
  and clears it on save/open/new; `dirty` + `document_version` ride the snapshot
  next to the Phase-10 status string. The UI title shows `name* — Musa CAD`, and
  New/Open prompt before discarding unsaved work. The UI shows the file dialog and
  issues a message but **never touches the store**.

## Consistent dark theme (dialogs included)

The frame was themed only by a QSS stylesheet, which native-style surfaces
(QFileDialog, QMessageBox, menus, window chrome) ignore -- so they rendered
light. `apply_dark_theme()` (the single startup entry point) now sets the
**Fusion** style, a **dark QPalette**, the **dark color-scheme hint**
(`QStyleHints::setColorScheme`, Qt 6.5+; compiled out on 6.4), and the QSS. The
palette is what reaches surfaces QSS can't, so dialogs match. File dialogs use
`QFileDialog::DontUseNativeDialog` so they render with our palette regardless of
the OS theme. (Server-side window-manager decorations are outside the app's
control on Qt 6.4; the color-scheme hint requests dark there on 6.5+.) Verified
by `MUSACAD_SELFTEST`: a freshly-built file picker and message box both inherit
the dark palette.

## Layers & properties (Phase 12)

A cross-cutting addition: the layer table and the ByLayer/override property model.

* **The model (`core/properties.hpp`).** `EntityProps` carries a layer index plus
  per-property ByLayer flags + override values; `Layer` holds name/colour/linetype/
  lineweight + on/frozen/locked. `resolve(EntityProps, Layer)` is the conceptual
  core: an explicit override wins, else the value is inherited from the layer.
  `EntityProps` was deliberately **8 bytes** (packed flags byte + `uint8`
  hundredths-mm lineweight, no `double`) so it's cheap on every entity -- the
  initial 24-byte version regressed inserts and was slimmed. It is now **16 bytes**,
  grown once and on purpose: an object's own transparency (`uint8`, 0-90 percent,
  255 ByLayer, 254 ByBlock), the ByBlock bits for colour / linetype / lineweight, and
  the `uint32` draw order (DRAWORDER). The order is not part of equality; the store
  stamps it as an object is added (`stamped`, from `kFirstOrder` in `kOrderStep`s, so
  Back has room below and Above / Under room between), an edit carries it in the
  captured command, a copy clears it (`as_new_object`). The scene turns each object's
  order into a depth (its rank, 0 on top .. 1 under; a layout's own objects in the
  nearer half, its viewports' model in the farther), carried per segment, point and
  fill vertex; the viewport writes depth for fills, wipeouts and images and only tests
  it for strokes, and PLOT paints everything sorted by it. The drawing file keeps the
  extras in trailing `XPROPS` and `DRAWORDER` records, leaving the 7 prop tokens alone.
* **Store.** Each Data struct gains an `EntityProps` column; the store owns the
  layer table (`layer 0` permanent at index 0) and the current layer. Layer CRUD
  is geometry-thread. **Delete rule (AutoCAD):** layer 0, the current layer, and
  non-empty layers can't be deleted; layer 0 can't be renamed; on removal, higher
  entity layer-refs shift down.
* **Creation & undo.** Fresh draws stamp the current layer (the `Add*` command's
  optional `EntityProps` is empty); `capture_entity` records exact props, so undo/
  move/copy/array/mirror/fillet/chamfer preserve layer + overrides. Property edits
  on a selection are erase+recreate groups, so they're undoable.
* **Snapshot / render (geometry-side resolution).** `build_render_snapshot`
  resolves each entity's effective colour, **skips off/frozen layers** entirely,
  and groups visible geometry into per-colour `ColorBatch`es. The renderer draws
  one small sub-range per colour (no shader change; draw calls scale with distinct
  colours, not entities). The snapshot also carries the layer table + current
  layer for the UI. **Pick/select** (`selectable()`) skips off/frozen/**locked**
  entities, so locked layers are drawn but inert across hover, click, window-
  select, erase, and every Modify pick. Linetype/lineweight are carried + round-
  tripped; visual stipple/weight rendering is deferred.
* **UI.** A dark, modeless Layer Manager (`LayerDialog`) -- table of name/on/
  frozen/locked/colour/linetype/lineweight with New/Delete/Set-Current/Assign --
  plus a ribbon current-layer combo and a Set-Colour override button. It reads the
  layer table from the published snapshot and issues commands; it never touches
  the store.
* **Persistence.** Native format **v2** serialises the layer table + per-entity
  props (round-trips losslessly; **v1 files load onto layer 0**, fully ByLayer).
  DXF writes a real **LAYER table** (TABLES section) and per-entity layer (code 8)
  + ByLayer colour (62 = 256) or true-colour override (420); import **reads the
  LAYER table** and assigns entities to real layers -- the Phase-11 faked default
  is gone. Verified Musa↔DXF (layers + effective colour) and in LibreCAD.

## Text & dimensions (Phase 13)

* **Vector text (`core/text/stroke_font`).** A single-stroke font (not an atlas/
  SDF): text is geometry, so it stays crisp at every zoom and batches with the
  existing line pipeline -- no texture backend. Covers ASCII 0x20-0x7E plus UTF-8
  `° ± ⌀`; lowercase renders as small capitals (a documented CAD-font
  simplification). `append_text_segments(text, origin, height, rotation, justify)`
  emits world-space segments; `text_width` drives justification + pick bounds.
* **TEXT entity.** `EntityKind::Text`; `TextData` (pos/height/rotation/justify +
  an (offset,len) into a shared char pool -- no fat inline buffer). Layer-aware,
  selectable (bbox), movable/rotatable/scalable (the transform helpers handle it),
  erasable. The snapshot tessellates each text to stroke segments in its resolved
  colour.
* **Dimensions.** `EntityKind::Dimension`; `DimData` stores **definition points**
  (a, b) + a placement point + a dimstyle index -- the measured value is
  **computed**, never baked (`dim_measure`), so editing the def points updates the
  dimension on the next snapshot. `compute_dim_geometry` (shared by the snapshot,
  the kernel pick path, and bounds) builds extension lines + the dimension line +
  arrowheads + the measured label under the style. **Solid: DIMLINEAR + DIMALIGNED.**
  Radius/Diameter/Angular are modelled (measure works) with geometry staged.
* **DIMSTYLE.** A style table parallel to the layer table ("Standard" at index 0):
  text height, arrow type (filled-triangle fan / tick) + size, extension offset/
  extension, decimal precision, text placement. Changing a style re-renders the
  dimensions that use it (snapshot recompute). Editable via a dark dialog.
* **Arrowheads** are real oriented geometry batched with everything else (a fan of
  lines fakes a filled triangle for the line renderer); draw calls stay bounded
  (per-colour batches -- 4 in the offscreen scene).
* **Associativity (honest level):** a dimension recomputes its value/label/geometry
  from its stored def points every snapshot build. Editing the def points (or the
  style) updates it; moving the *referenced entity* does **not** auto-update the
  dimension (def points are independent copies). True geometric association is
  deferred.
* **Struct sizes:** `TextData` 56 B, `DimData` 72 B -- their own arenas, so the hot
  `LineData` stays 40 B (insert baseline unchanged, ~30-50 ns/line).
* **Persistence:** native **v3** round-trips text + dims + dimstyles losslessly
  (v1/v2 still load -- no annotations); DXF writes/reads TEXT + linear DIMENSION +
  the DIMSTYLE table (LibreCAD-verified).

## Lineweight rendering & solid arrowheads (Phase 14)

* **Thick lines via screen-space expansion (not `glLineWidth`).** A second line
  pipeline (`shaders/thickline.*`, `Topology::TriangleStrip`) draws each segment as
  an instanced 4-vertex quad expanded perpendicular to the segment by a pixel
  half-width in the vertex shader. Core-GL `glLineWidth` is unreliable/capped, so it
  is not used for scene geometry. Caps are square (each end extended by the
  half-width) so polyline joins overlap with no gaps -- a cheap stand-in for true
  miter/round joins (deferred).
* **mm -> pixels.** Lineweight (the Phase-12 per-entity uint8 hundredths-mm,
  resolved ByLayer/override) maps to a *fixed screen* width `px = max(1.5, mm*6)` --
  zoom-independent, matching AutoCAD's default lineweight display. "Display to
  scale" (world-proportional) is deferred. Offscreen-measured: LWDISPLAY-off ~1 px,
  default 0.25 mm ~2 px, 1.20 mm ~8 px.
* **LWDISPLAY.** A drawing-wide flag (`SetLineweightDisplayCommand`, default **on**)
  published in the snapshot and read per-frame at draw; off -> a thin 1 px default.
  A checkable **LWT** ribbon button toggles it.
* **Batching stays bounded.** Lines batch by **(colour, lineweight)**; fills by
  colour. A 1,000,000-line scene still draws in <= 6 calls at ~94 FPS offscreen
  (4-vertex expansion vs the old 2-vertex line). Insert baseline unaffected
  (~30 ns/line) -- rendering is downstream of the store.
* **Solid arrowheads (`Topology::Triangles`, `shaders/fill.*`).** A fill channel
  carries filled triangles (3 Vec2 each) batched by colour. `append_arrowhead`
  emits **filled / dot** as triangle fans and **open / tick** as line segments,
  oriented and sized to the style. Shared by dimensions and leaders.
* **DIMSTYLE colour expansion.** The style carries per-element `ElementColor`
  (ByLayer-or-explicit) for dim line / extension line / text / arrowhead, plus a dim
  lineweight. `compute_dim_geometry` returns each element list with its resolved
  colour; the snapshot routes them into the right batches. A style change re-renders
  every dimension that uses it; the dark dimstyle dialog edits these.
* **Remaining dimension types + leader.** On the shared model (def points ->
  computed geometry): **DIMRADIUS** (centre->edge, R-prefix), **DIMDIAMETER**
  (through-centre, diameter prefix, two arrows), **DIMANGULAR** (vertex + two ray
  points -> arc + degree). **Leader** is a new `EntityKind::Leader` (`LeaderData`:
  tip + knee + text in the shared char pool, own arena) sharing the arrow +
  stroke-font machinery. All are layer-aware, selectable, undoable, round-trip the
  native format; DXF writes each DIMENSION subtype (group code 70) + a LEADER (the
  leader label re-imports as a separate TEXT -- stated honestly).
* **Struct sizes:** `LeaderData` 64 B and `DimStyle` 96 B in their own arena/table;
  the hot `LineData` stays **40 B** and insert holds at ~30 ns/line.
* See `docs/AUTOCAD_CONFIG.md` for the full configurable-options roadmap.

## HATCH: SOLID fills + boundary tracing (Part A)

* **Entity model.** `EntityKind::Hatch`; `HatchData` keeps only the boundary as
  **closed loops in world coords** (loop 0 = outer, the rest islands/holes) in a cold
  arena (`hatch_vtx_pool_` + per-loop lengths) plus pattern name/scale/angle/origin and
  the universal `EntityProps`. Hot structs stay unfattened (`LineData` still 40 B);
  `family_of(Hatch) = HatchFamily`. Like every other entity it round-trips the native
  format (v-bump) and DXF (codes 2/70/91/92/93/72/41/52/10-20), is MATCHPROP-matchable,
  and is editable through the Phase-22 PR registry (Pattern/Scale/Angle/Origin).
* **SOLID fill is derived, not baked.** `hatch::triangulate_filled` (an exact
  **trapezoidal decomposition** with the even-odd rule, so holes drop out with no
  ear-clipping or stair-stepping) runs at snapshot time and feeds the Phase-14 fill
  channel — so a hatch **plots as PDF vectors** with no special case, and SOLID is a
  pattern *name*, not a separate entity. (Line patterns = Part B.)
* **Two boundary modes (engine-side; the UI never touches the store).**
  `HatchFromSelectionCommand` turns pre-selected closed polylines into loops (even-odd ⇒
  nested loops become holes automatically). `HatchPickPointCommand` traces the boundary
  from an internal point: `hatch::trace_boundary` gathers candidate segments from all
  curve-like entities (tessellated), builds a **planar arrangement** — `split_at_intersections`
  cuts every segment at crossings and T-junctions so a *partitioning* chord wires into the
  edges it touches — then ray-casts from the pick and walks the enclosing face (both
  handedness, validated by point-in-polygon, smallest enclosing wins). Closed entities
  fully inside that don't contain the pick become islands. No closed boundary ⇒
  "Valid hatch boundary not found." (AutoCAD's message).
* **Block references (#300).** `hatch::trace_area` returns the face round the pick *and* the
  islands (every separate closed piece of the arrangement inside it, as its outline); a piece to
  the right of the pick that cannot enclose it is walked past, so an island between the pick and
  the outline no longer hides the outline. `BlockBoundaryCache` (`block_boundary.hpp`) keeps the
  shape of each block definition once (`resolve_block_boundary`: lines, arcs, circles and
  polylines of the block and its nested blocks, members on off/frozen layers left out, text
  and attribute boxes, the outline of each closed shape) and places a reference with its own matrix; a clipped
  reference, or one with attribute values of its own, is worked out for itself. It is dropped
  when the block table, the layers' on/frozen states or ATTDISP change. `hatch_boundary_in`
  first traces what is not a block, then looks only at the references whose box meets that area
  (the engine's spatial grid), or at all of them while there is none. A reference whose box meets
  no other reference, no edge and not the pick contributes its cached outlines as islands; the
  others join the arrangement. Gap tolerance does not join the ends of block objects. Hatches
  are not associative with objects inside blocks (`objects_under` and the hatch followers
  skip inserts), as in AutoCAD. `d:hatch_at` of the module API goes through the same routine.
* **Selection + reshape.** A picked hatch publishes a grip at every boundary vertex
  (`grips_of`/`edit_for_grip_drag`, flat index across loops) so it reads as selected and
  each joint is **draggable to reshape**. Its fill triangles are also surfaced in
  `selected_fill_vertices` so the renderer **tints the whole fill** in the selection
  colour (the fill never vanishes on select).
* **Scene-fill buffer invariant (renderer).** `fill_buffer_` holds **persistent scene
  fills only** (arrowheads + hatches), re-uploaded just when `geometry_version` changes.
  Transient overlay fills (grip squares, grip-drag preview, the selection tint) MUST use
  the per-frame `aux_buffer_` — never `fill_buffer_`. Clobbering the scene buffer with
  overlay data makes fills vanish on the next non-geometry frame (selection) and flicker
  during zoom; keeping the two separate is what fixes both.
* **Line patterns (Part B).** `hatch_pattern.{hpp,cpp}` add a `.PAT` parser (`parse_pat`)
  and a built-in stock library (`builtin_pattern` / `builtin_pattern_names`) authored from
  the public .PAT format — ANSI31–ANSI38 plus common geometric fills; **not** copied from
  Autodesk's acad.pat (load that with `parse_pat` for the vendor set). A pattern is a list
  of line families `{angle, origin, delta-x (per-row dash stagger), delta-y (perpendicular
  spacing), dashes}`. `generate_pattern_segments` walks each family's parallel lines over
  the region's bbox and, per line, finds boundary crossings (half-open signed-distance
  rule, even-odd so islands carve out), emitting **solid spans or dash sub-segments clipped
  to the inside intervals** — derived-not-baked, scaled by pattern_scale, rotated by
  pattern_angle, anchored at pattern_origin. In the snapshot the hatch loop branches:
  `SOLID` → fill triangles; any known pattern → clipped **lines** routed into the normal
  (colour, lineweight) line batches (so they batch with all geometry and **plot as
  vectors**); unknown name → nothing. SOLID stays the special name — one entity, one
  snapshot path, patterns are not a fork. A per-family line cap guards tiny-scale blowups.

## Object-aware dimensioning & AutoCAD-accurate lineweight (Phase 15)

* **AutoCAD-accurate lineweight (corrected).** The Phase-14 mapping
  (`px = max(1.5, mm·6)`, a magic constant) is replaced by a DPI-anchored one:
  `px = max(1.0, mm × device_px_per_mm)` with `device_px_per_mm = screen_DPI / 25.4`.
  (Phase 19 corrects a HiDPI bug here: `physicalDotsPerInch` is actually a *logical*
  density, so the effective px/mm must also be multiplied by the device-pixel-ratio —
  see "HiDPI / device-pixel-ratio correctness" below.) The renderer defaults to a
  96-DPI assumption (~3.78 px/mm) for offscreen/test use.
  "Default" (and any sub-pixel weight) floors to a **1px hairline** — exactly how
  AutoCAD shows the default lineweight. Still zoom-independent (no camera scale).
  Verified pixel widths @96 DPI: 0.25mm→1, 0.50mm→2, 0.70mm→~3, 1.00mm→4, 2.00mm→8.
  LWDISPLAY off → 1px everywhere. The AutoCAD ladder (0.00…2.11 mm) is the stored
  set; the mapping is continuous over it.
* **Object-aware dimensioning.** Dimensions are created by *selecting the object*,
  not by picking raw construction points. A single message,
  `AddObjectDimensionCommand{type, pick1, pick2, pick_radius, …}`, is resolved on
  the **geometry thread** by `apply_object_dimension`: it `pick_nearest`-resolves the
  entity (via the spatial index + `selectable()` gate, so off/frozen/locked layers
  are respected) and reads the entity's intrinsic geometry —
  - **Radius/Diameter** ← a Circle/Arc's own centre + radius (edge along `pick2`),
  - **Linear/Aligned** ← a Line's endpoints, or the nearest Polyline segment
    (`nearest_pl_segment`, shared with fillet/chamfer); `pick2` is the dim-line
    placement,
  - **Angular** ← two Lines/edges: vertex = their intersection, rays from each
    direction.
  One code path per type; the UI commands and the smart DIM only *choose the type*
  and submit — they never duplicate the dimension math. The UI never touches the
  store (it submits a pick, the geometry thread reads the geometry).
* **Storage = def points only (no entity reference).** The resolved entity is
  converted to def points **at creation** and stored in the existing `DimData`
  (still 72 B; `LineData` still 40 B — no shared struct grew, no native/DXF format
  bump). This keeps the Ph13 "value computed from def points" rule and makes the
  **dangling-reference problem impossible by construction**: deleting (or editing)
  the source entity leaves the dimension intact with its captured geometry — the
  same associativity level as before (def-point edits update the value; the source
  entity is not back-referenced), stated honestly.
* **Smart DIM (dispatch, not duplicate).** `DimCommand` previews the type as the
  cursor rolls over candidates and dispatches on pick. Hover flows render-side →
  UI: the geometry thread already publishes `snapshot.hover`; the viewport caches
  its `EntityKind`, the main-window timer pushes it to the processor
  (`set_hovered_kind`), which fires the active command's new `ICommand::hover()`
  hook. `DimCommand::hover` updates the prompt ("…→ Diameter"); `DimCommand::input`
  reads `CommandContext::hovered_kind()` at pick time to choose
  circle→diameter / arc→radius / line·poly→linear, then submits the shared
  `AddObjectDimensionCommand`. (Two-line angular stays on DIMANGULAR.)

## Zoom-adaptive tessellation, round joins & dimension preview (Phase 16)

The "thin/dashed arc" report was a **continuity** problem, not a weight problem:
curves were sampled at a fixed *world-space* tolerance, so zooming in stretched the
chords into visible facets, and the square-cap join left notches. Both are fixed
here; stored geometry stays parametric throughout.

* **Zoom-adaptive curve tessellation (Part A).** `arc_segments` already sampled to a
  chord tolerance; the tolerance is now derived from the **view scale**. The viewport
  emits `SetViewScaleCommand{world_per_px}` **only when the camera scale changes**
  (detected once per frame in the render loop; zoom/resize change it, pan does not).
  The geometry thread buckets it to **half-octaves** (`round(log2(world_per_px)*2)`)
  and, only on a **bucket change**, sets `geom_dirty_` and rebuilds the snapshot with
  `tolerance = 0.3px × world_per_px`. So: panning never re-tessellates; a meaningful
  zoom step does; tiny zoom jitter within a bucket is a no-op. It rides the existing
  command queue + snapshot — no new handoff, no synchronous per-frame geometry query;
  the renderer still only reads snapshots. **Stored curves remain parametric**
  (center/radius/def-points) — only the per-snapshot render payload is sampled; no
  segment list is ever baked into storage. Work is bounded by `kMaxArcSegments`
  (8192/curve); a screen-filling circle needs only ~128 segments at 0.3px error, so
  the cap is generous headroom. Measured: 5000 circles re-tessellate 7→158 segs/circle
  coarse→fine and render (790k segments) in ~6 ms/frame at 4 draw calls.
* **Round joins/caps (Part B).** The thick-line shader no longer relies on
  square-cap extension to fill joins. The vertex stage passes the segment endpoints +
  half-width (flat) and the fragment stage keeps only fragments within the half-width
  of the segment (a **capsule SDF**, `discard` outside). Every segment thus has round
  caps; consecutive segments of a tessellated curve share a vertex, so their round
  caps overlap and fill the join with no gap or notch on the outer bend — proper round
  joins with **no extra geometry and no extra draw call** (the quad already extends by
  the half-width). Cost is one segment-distance test per fragment plus a little cap
  overdraw. Draw calls stay ≤ 6.
* **Dimension placement preview (Part C).** During the placement step every dimension
  rubber-bands the **full** geometry (ext + dim lines, arrowheads, and the live
  measured label) at the cursor, committing on click — the Phase-7 render-side preview
  pattern (`PreviewKind::Dimension`), composed UI-side in `rebuild_overlay` via
  `core::compute_dim_geometry`, honoring ORTHO/POLAR/snap through `resolve_pick`.
  Two-point dims carry their def points in `PreviewSpec.points`; **object** dims
  resolve their def points **once at the object pick** via the non-mutating
  `ResolveDimObjectCommand` (which shares `resolve_dim_defs` with the create path — no
  duplicate logic) and the geometry thread publishes them in the snapshot
  (`pending_dim_*`, plus `dimstyles` for the style); the per-cursor preview is then
  pure UI with **zero geometry round-trip and zero store/op-log mutation during the
  drag** (radius/diameter recompute the edge from the cursor; angular's geometry is
  fixed by its two lines so its preview is shown for confirmation). The commit path is
  unchanged. No shared per-entity struct grew (`LineData` 40 B, `DimData` 72 B); the
  snapshot gained transient preview fields only. Native/DXF formats unaffected.

## Grip editing — direct manipulation (Phase 17)

The first non-command editing path: select an entity, drag a grip handle, release to
commit. It reuses the transient-preview-then-commit discipline (Phase 7) for *editing*.

* **One grip module (`core/grips`), no duplicated logic.** `grips_of(store, h)` returns
  an entity's grips (per-kind), and `edit_for_grip_drag(store, h, index, newpos)` returns
  the **edited entity as an `Add*` command** (capture → mutate the relevant parameter →
  parametric result, props preserved). The engine's `capture_entity` and `create_entity`
  were extracted here (`capture_entity`, `add_command_to_store`) so the create/undo path,
  the move path, and grip editing all share one definition.
* **Transient, render-side, commit-on-release.** A `GripDragCommand{Begin|Move|Commit|Cancel}`
  drives the lifecycle on the geometry thread. `Begin` arms `(handle, grip)`; `Move`
  records the resolved target; `Commit` applies the edit as **one undo group**
  (capture original → remove → create edited, exactly the move pattern); `Cancel`/Esc
  drops it. **No store mutation or op-log entry during the drag** — the preview is
  computed by running the edited command through `build_render_snapshot` on a **reused
  temporary store** and published as `grip_preview_segments`/`fills` in the snapshot, so
  the real store and undo log are untouched until release. This rides the existing
  command queue + snapshot (no second handoff, no synchronous per-move query); the
  renderer only reads snapshots.
* **Grips on the snapshot.** The engine publishes `grips` (pos + handle + index + kind)
  for the selected set (gated by `selectable()` — off/frozen/locked layers get none) and
  a `hot_grip` (the grabbed grip, else the nearest to the cursor within the aperture).
  The renderer draws grip squares in **screen space** (fixed pixel size; blue, hot=red),
  batched into at most two fill draws; the drag preview is at most two more — draw calls
  stay bounded. The UI caches `grips` for GUI-thread hit-testing; a press near a grip
  sends `Begin` (and sets the processor's last-point to the grip origin so ORTHO/POLAR
  resolve relative to it); moves send `Move` with the `resolve_pick`-resolved target
  (OSNAP/ORTHO/POLAR honored); release sends `Commit`.
* **Per-entity grips.** Line (2 endpoints + midpoint-move), Circle (centre + 4
  quadrant-radius), Arc (centre + 2 endpoints[angle] + mid[radius]), Polyline/Rectangle
  (per-vertex move), Text (insertion). Dimensions get the richest set. **Phase 19**
  expands a Linear/Aligned dimension to a **full 5-grip set** — both extension-line
  origins (def points), **both dim-line ends (feet)**, and the offset midpoint — so it
  is grabbable from many points, not one central handle. Dragging a def point
  **re-measures** (live value); dragging any of the three dim-line grips (the two feet
  or the midpoint) slides the whole dim line to the cursor (value unchanged), placing
  the dimension anywhere. This needed **no edit-path fork**: `edit_for_grip_drag` maps
  grip index 0→`a`, 1→`b`, and any index ≥2→`line_pt`, so the extra feet are just more
  entries in `grips_of` — all on the existing `DimData` (no struct change). Radius/
  Diameter keep centre-move + edge-re-measure + placement; an independent text-only
  reposition grip stays deferred (needs a stored text offset + format bump). Object-based
  dims store def points only (Ph13/Ph15), so a def-point drag re-measures from the dragged
  points — the source entity is never back-referenced, so there is **no dangling reference**.
* **Stays parametric.** Dragging a circle quadrant changes its `radius`, not a baked
  segment list; dimensions stay def-points. No per-entity struct grew (`LineData` 40 B,
  `DimData` 72 B); grips are computed on demand, not stored. A grip-edited drawing
  round-trips native + DXF unchanged (it produces ordinary entities).

## Polyline arc segments (bulges)

Filleting a rectangle/polyline corner used to **bake** the round as ~13 straight
vertices, so it had no radius and couldn't be dimensioned. Polylines now carry true
arc segments (AutoCAD LWPOLYLINE-style **bulges**), so a fillet is a real arc with a
recoverable radius.

* **Model.** Each vertex `i` has a bulge `b = tan(θ/4)` for the segment `i→i+1`
  (`0` = straight; sign = direction). `math.hpp::arc_from_bulge(p0,p1,b)` recovers the
  arc (centre, radius, start angle, signed sweep). Stored in a parallel `bulge_pool_`;
  `PolylineData` gains a `bulge_offset` (sentinel `kNoBulges` for the common all-straight
  case, so straight polylines store **zero** bulge data). `PolylineData` grew 20→**24 B**;
  no other struct changed and the insert baseline is unchanged (~37 ns/line).
* **One geometry definition.** The kernel's polyline `tessellate` walks segments and
  samples bulged ones to the **zoom-adaptive chord tolerance** (Phase 16), so render,
  selection, hover, and pick all show smooth arcs from a single place; `entity_bounds`
  samples arc segments so the AABB encloses the bow. Stored geometry stays parametric —
  bulges, never baked facets.
* **Fillet produces a bulge.** `fillet_pl` now replaces the corner with its two tangent
  points and records the arc as a bulge on the first (no facets). Chamfer stays straight.
* **Dimensioning the fillet (the fix).** `resolve_dim_defs` Radius/Diameter accepts a
  **polyline**: it finds the arc segment nearest the pick and reads its bulge's
  centre+radius — so DIMRADIUS/DIMDIAMETER work on a filleted corner.
* **Edits + persistence.** `AddPolylineCommand.bulges` flows through capture/create and
  the transforms (mirror negates bulges; translate/rotate/scale keep them); grips move
  vertices and keep bulges (the arc recomputes). Native format **v5** appends per-vertex
  bulges (v1–v4 load as straight); DXF reads/writes LWPOLYLINE **code 42**
  (LibreCAD-verified). `DocPolyline.bulges` carries them in the IR.

## DWG import/export via an external converter (Phase 27)

DWG support the FreeCAD way: Musa CAD invokes a **separate external converter
program** and reads the DXF it produces. It reuses the existing DXF importer/
exporter end to end.

* **LGPL process boundary (the rule).** Musa CAD is LGPL; the DWG converters
  (LibreDWG = GPL, ODA File Converter = proprietary) are **never** linked, bundled,
  vendored, or added to the build (no FetchContent/vcpkg/find_package for any of
  them — verified: nothing DWG-related is in any CMakeLists). The converter is the
  **user's** install, discovered at **runtime**, and invoked as a subprocess. The
  licensing boundary is a process boundary — no GPL code enters the Musa CAD build
  or shipped artifacts.
* **Discovery + invocation** (`ui/dwg_converter.{hpp,cpp}`, Qt-only, in the UI layer
  so core stays Qt-free). `DwgConverter::discover()` order: (1) the configured
  `QSettings io/dwg_converter_path` (kind inferred from its basename), (2) ODA File
  Converter on `PATH`, (3) LibreDWG `dwg2dxf` on `PATH`. `to_dxf`/`to_dwg` are
  synchronous (`QProcess` + start/run timeouts + stderr capture, `QTemporaryDir`
  workspace) and build the per-kind command line: Generic `<prog> <in> <out>`,
  LibreDWG `dwg2dxf -y -o <out> <in>`, ODA's directory-batch protocol. No converter
  found → `install_hint()` (what to install / how to point Musa CAD at it) — a clear
  message, never a crash or silent failure. A **"DWG Setup" dialog**
  (`configure_dwg_converter`) makes that actionable: it shows the detected converter,
  lets the user **Browse** to one (`from_program`) or **auto-detect on PATH**
  (`discover_on_path`), links to the ODA/LibreDWG downloads, and saves the
  `io/dwg_converter_path` setting. When Import/Export DWG finds no converter it offers
  a "Configure…" button straight into this dialog (no dead-end). Auto-download/install
  is deliberately NOT done — a GPL/proprietary converter can't be fetched+installed for
  the user (licensing/EULA/per-platform installers/security); the user installs it, the
  dialog points at it.
* **Off the UI thread, responsive.** The conversion is a separate OS process; the
  blocking call runs on a short worker thread behind a modal indeterminate progress
  dialog that pumps the event loop (`run_with_progress`). The store is never touched
  during conversion.
* **Open is import.** OPEN, a dropped file, the command line, the file manager and Finder all
  end in `MainWindow::open_drawings()`. `drawing_kind()` goes by the extension, then by the
  content. A drawing from a DXF or DWG file remembers its source, so Save suggests a `.musa`
  name beside it and relative references are found. A second program hands its files to the
  first through `OpenRequests`, a local socket of the same user.
* **Import = convert then the EXISTING fail-safe DXF load.** DWG → temp DXF →
  `open_from(tempDxf, dxf=true)` → `OpenDocumentCommand` → the geometry thread's
  `load_document_replace` (one op; store unchanged on any converter/parse error).
  The **gap catalog** is the existing importer's itemised `IoResult` message
  ("Imported N…; skipped K unsupported (HATCH x12, IMAGE x4, …)") — echoed to the
  command line **and** written to `<source>.dwg.import.log`, so migration gaps are
  recorded, not silently dropped. The prioritised fidelity backlog lives in
  [the earlier deferred-work notes](https://github.com/MusaCAD/MusaCAD/blob/bf479901fecccf3ed92ca2158648fd320156c0b9/docs/TODO.md).
* **Export = the EXISTING DXF export then convert.** `SaveDocumentCommand{tempDxf}`
  (geometry thread) → wait for the temp DXF → `to_dwg(tempDxf, out.dwg, "ACAD2018")`.
  Honestly two-stage lossy: capped first by Musa→DXF fidelity, then by the converter
  (dimensions/layers/linetypes/text round-trip; exotic content does not). Default DWG
  version ACAD2018 (widely compatible). External-tool verification is the user's to
  run (no converter in the build env).
* **Wiring + tests.** Ribbon Import/Export DWG buttons + `DWGIN`/`DWGOUT` aliases
  (via the `ViewControl` callback pattern). No data-model change; no second DXF path.
  Tests drive the full pipeline with a **mock converter** (`<prog> <in> <out>` that
  copies bytes, with a fake-DWG-that-is-DXF fixture) since no real converter exists in
  CI — proving discovery, off-thread convert, fail-safe load, the gap catalog, and the
  export round-trip.

## DYN autocomplete + parametric command dialogs (Phase 26)

Two input surfaces over the existing pipeline — no new command/coordinate/
suggestion logic.

* **DYN autocomplete = the Ph6 source at the cursor.** `DynInput` gains a
  `QListWidget` dropdown driven by `primary_->textChanged` → the **same**
  `processor_->registry().suggest()` the bottom command line uses (one suggestion
  source). It shows only while idle (a command token, not a value), anchored just
  below the cursor field in global coords. The popup is a top-level **`NoFocus`**
  window so it never steals typing from `primary_` (the focus lesson); DYN's
  `eventFilter` drives it with the Ph6 keys (Down/Tab next, Up/Backtab prev, Esc
  closes the list only, Enter runs-if-complete-else-accepts). It hides when DYN
  hides.
* **Draw/transform commands stay interactive (the AutoCAD model).** A ribbon draw
  button **starts the command** (e.g. `submit_line("C")`) exactly like typing the
  alias — it prompts *"Specify center point"* and the user **picks on screen**; it
  never opens a fixed-position dialog that places at 0,0. The cursor-anchored
  value surface during the command is **DYN** (Ph25), which mirrors the live prompt
  and accepts the same input as the command line — that is the "floating box," not a
  separate modal. (An earlier attempt at upfront draw modals was removed: a modal
  that asks for position cannot be "identical to the command line"; DYN is.)
* **Command options work identically in both surfaces.** Option keywords are part
  of the command's state machine, so the command line *and* DYN get them for free.
  CIRCLE now offers *"Specify radius or [Diameter]"* — typing `D` switches the value
  step to a diameter (the prompt, which DYN mirrors, shows the option). RECTANGLE's
  length/width and the rubber-band come through DYN's live dimensional input (Ph25).
* **Multi-parameter dialogs stay the Ph11 ParameterDialog.** ARRAY (which has many
  parameters and matches AutoCAD's array dialog) keeps its collect-and-submit dialog
  via `array_dialog_spec()`/`submit_array_from_dialog()`. New parametric *commands*
  (e.g. a future POLYGON) follow the same pattern when a dialog genuinely fits.
* **Focus + threading.** The autocomplete popup is NoFocus; ARRAY's dialog is the
  existing non-modal `ParameterDialog`. Neither changes the Delete/Esc/click/drag/
  grip/double-click/PR + command-line + DYN routing — verified real-window. No
  data-model change; insert/draw-call baselines unchanged.

## Dynamic Input (DYN / F12) — type at the cursor (Phase 25)

### Current canvas presentation (v0.9.0)

The viewport rasterizes dimension captions, values and tracking text with the platform
UI font on the UI thread, using bounded glyph-run and advance caches. Adjacent pixels
with equal coverage become spans of triangles. `DynLabel` carries immutable local
coverage vertices and measurements to the render thread. A dedicated text shader blends
the coverage, giving antialiased type without multisampling the drawing geometry. `layout_dyn_labels`
projects anchors through the current render camera, clamps boxes to the viewport and
avoids earlier fields and the command prompt. The common canvas batch renderer draws
backgrounds, selection, filled glyphs, borders, carets and constraint locks. No Qt font
calls or command parsing run on the render thread. Command prompts and input values
occupy separate rows; dimensional prompts include keyboard hints. The input buffers and
command state machines remain the source of truth, independent of display elision.

Command answers on the canvas: Dynamic Input hides the command line, so a second
`FanoutOutput` sink (`CanvasSink` in `MainWindow`) hands every echo to
`ViewportWindow::add_canvas_message`. `command::CanvasMessages` (no Qt, no clock of its
own; callers pass the time) keeps the lines: which are alive, how long (CLIPROMPTTIME plus
a little per character; a multi-line answer goes together), the last CLIPROMPTLINES of
them, or the first lines of a long answer with "F2 shows all". `looks_like_error` marks
errors. The viewport lays them out in `build_message_ui` into `RenderOverlay::message_ui`,
which the renderer draws with the other canvas surfaces (glyph coverage and panel alpha
carry the fade; errors have their own text colour). It sits at the bottom centre, not at
the cursor, and moves to the top when the cursor comes close. A single-shot timer repaints
only while something fades. F2 (`toggle_command_history`) opens the scrollback in a window
of its own, because showing the dock would resize the drawing under the user's hands.

While a module's form is in its window (`ViewportWindow::form_open_`) the prompt tip is not drawn,
and `ModuleCommand::ask_form` sets the prompt to the form's title, so the prompt of the step
before does not stay behind.

The prompt tip beside the cursor (`build_sub_prompt_ui`) takes its layout from two pure functions in
`render/prompt_tip.hpp`, tested without Qt. `wrap_prompt` breaks the prompt after spaces and
slashes into at most three lines of the tip's width, and only a prompt that needs more gives its
long `[...]` option lists to the Down-arrow menu (`[↓]`). `place_tip` puts the box right of and
below the cursor, moves it left at the right edge, and above the cursor at the bottom edge, so it
never lies over the cursor.

The earlier implementation notes below describe the evolution of the input routing.


AutoCAD-style Dynamic Input: a cursor-anchored surface so the user types commands
and values AT the crosshair. It is a new **input surface**, not new command logic.

* **Thin over the existing pipeline.** `DynInput` (a frameless `Qt::Tool` window that
  floats over the GL viewport and can take keyboard focus) routes everything through
  the **same** `CommandProcessor`: typed text goes to `submit_line` (the Ph4 coordinate
  parser, Ph6 tokens), and it *reads* `processor_->preview()` + `last_point()` for live
  values. No command/coordinate parsing is duplicated. A `FanoutOutput : CommandOutput`
  fans the prompt/echo to both the bottom command line and DYN, so the two surfaces are
  always in sync and the command line keeps working unchanged.
* **F12 toggle, persisted.** A status-bar `DYN` toggle / F12 turns it on/off; the state
  is saved in `QSettings` (the one persisted UI toggle). OFF == pre-Ph25 behaviour. The
  self-test/dump harness ignores the persisted value and runs DYN-off, so the canonical
  default runtime state (Ph9) is unchanged regardless of a developer's preference.
* **The focus-capture rule (the make-or-break).** When DYN is on, the DYN field **holds
  keyboard focus**, re-acquired only after a *viewport* pick/select (the
  `pickerInteracted` signal → a deferred refocus) — never on a timer, so it can't steal
  keys the user directed at the command line or PR (those, when focused, get the keys
  via normal Qt routing). The global Delete/Backspace erase-selection binding treats the
  DYN field exactly like the command line: it yields only when DYN is *typing* (field
  focused **and** non-empty); an empty focused field still lets Delete erase the
  selection. Esc routes from the field to the viewport's `handle_escape()` (cancels a
  grip drag or the command). Mouse picks / drag-select / grip / double-click are mouse
  events — unaffected by keyboard focus. Verified real-window: every prior gesture still
  works with DYN on.
* **Live dimensional input.** The viewport already computes the constrained (ortho/
  polar/snap) cursor and the `PreviewSpec` in `rebuild_overlay`; it emits the constrained
  cursor (`constrainedCursorMoved`) and DYN derives the display values — length/angle
  (line), radius (circle), width/height (rectangle) — and shows them as placeholders.
  Typing an exact value commits through the **same** command step as a click by
  composing the existing coordinate string (`@len<ang`, `@rad<ang` rel. to centre,
  `@w,h`) from typed-or-live values and submitting it; ORTHO/POLAR/snap are honoured
  because the angle comes from the constrained cursor. Tab switches the two fields.
* **No data-model change; threading intact.** DYN is pure UI glue over the processor;
  the renderer/snapshot are untouched. Insert/draw-call baselines unchanged.

### Command-control keys (Esc / Enter / Space) — the one carve-out

When DYN is on (canvas mode) the on-canvas fields are GL-rendered in the viewport and
their keystrokes are routed by the **app-wide event filter** (`MainWindow::eventFilter`,
the same `qApp` filter as the Delete fix). The dimensional-rubber-band and sub-prompt
routers (`ViewportWindow::dyn_handle_key` / `sub_prompt_handle_key`) return *false* for
Esc and empty Enter "so the caller cancels/ends" — but in canvas mode the classic command
line is hidden, so a fallen-through key reaches no focused widget and is **lost** (the
recurring keyboard-routing bug). Space was never handled at all.

The fix is a single **command-control carve-out** at that one event filter, ahead of the
DYN routers, active only when `processor_->has_active_command()` **and** canvas mode
(`dyn_action_->isChecked()` — so F12-OFF classic is untouched and the command line still
handles these keys). A focused dialog / Properties field keeps its own keys; the hidden
command-line / DYN widgets do not exempt it.

* **Esc** → `viewport_->handle_escape()` (grip-drag cancel, else `processor_->cancel()`),
  then `rebuild_overlay()` clears the rubber-band + fields at once. Esc is **never**
  swallowed by DYN, even with a pending typed value — it cancels the command outright.
* **Enter / Space** (Space ≡ Enter for command flow) → `viewport_->dyn_end_step()`, the
  AutoCAD two-step: a pending typed value commits (`dyn_commit`, or the sub-prompt's
  `submit_line(sub_entry_)`), keeping the command running; with nothing typed it
  `submit_line("")` to end the step (which ends LINE at a next-point prompt).
* **Tab / Shift-Tab** are untouched — they fall through to `dyn_handle_key` and still
  cycle fields. Digit/`.`/`-`/Backspace field editing is unchanged.

### Starting a command cancels the one in progress (one dispatch site)

`CommandProcessor::start_command(alias)` is the single command-start entry. It now runs a
held command's `cancel()` cleanly **first** (dropping its preview/rubber-band and any
pending op-log group) before constructing the new one, instead of letting `active_ =
std::move(cmd)` destroy it mid-flight. The current **selection is preserved** (`cancel()`
never clears it). Ribbon command buttons (`add_cmd`) now call `start_command` directly
rather than `submit_line` — a ribbon click is an unambiguous command start, whereas
`submit_line`'s typed-text path feeds the active command as input (so a mid-command typed
keyword like LINE's `C`/`U` still routes to the command, AutoCAD-correct). `start_command`
is the one place the cancel-current rule lives, so every path that reaches it (ribbon,
shortcut, programmatic) gets the clean hand-off for free.

## Dimension properties in PR — per-dimension overrides (Phase 24)

The Properties palette's deep Dimension group edits **per-dimension overrides**
(this dimension only; the shared DIMSTYLE is untouched — that lives in the DIMSTYLE
dialog), exactly like AutoCAD's PR.

* **Override model = the Ph12 ByLayer/override shape.** `DimOverrides` (in
  `properties.hpp`) is a compact **presence bitmask + values** for the 8 PR-editable
  fields (arrow type/size, dim/ext/text colour, text height, text placement,
  precision). A set bit means "override; use this value", no bit means **ByStyle**.
  It lives inline in `DimData` (the dimension's own arena) — hot structs
  (`LineData` 40 / `CircleData` 32) are untouched; `DimData` grows 56→112 B
  (`DimOverrides` is 40 B), which is fine for the few-and-cold dim arena.
* **One resolution path.** `compute_dim_geometry` (the single place dims resolve
  appearance) applies overrides first via `apply_dim_overrides(style, d.overrides)`
  → an effective style, then the body reads that exactly as before. Override-first-
  else-style, no parallel resolution. So a non-overridden field follows its DIMSTYLE
  (and tracks style edits), while an overridden field stays put — proven by a test
  mirroring the Ph12 colour test.
* **Flows through capture→recreate (undo).** `AddDimensionCommand` gains
  `overrides` (authoritative — `capture_entity` reads it from `DimData`,
  `add_command_to_store` writes it back) plus a `dim_style` snapshot
  (`capture_entity` fills it from the store; **used only for PR effective-value
  display, ignored on recreate**). Edits and reset-to-style ride the Ph22
  `SetPropertyCommand` path → one undo group; Ctrl+Z restores.
* **PR group via the registry (no framework change).** 8 descriptors registered
  with `applies = is_dimension` under group "Dimension" — the per-type registration
  Text/MTEXT established, just more rows. Each row reads the **effective** value
  (override if set, else the captured style) and its ByStyle/Overridden state, and
  offers reset-to-style. Reused `ColorOverride` (its inherit button reads "ByStyle"
  for the dim group); added three editors mirroring existing ones —
  `NumberOverride` (value + ByStyle reset) and `DimArrowTypeCombo` /
  `DimPlacementCombo` (index 0 = ByStyle, like LinetypeCombo's ByLayer). Multi-dim
  selection reuses the `*VARIES*`/set-all aggregation. Covers LINEAR/ALIGNED/RADIUS/
  DIAMETER/ANGULAR; the standalone LEADER's arrow is deferred (Planned).
* **Persistence.** Native **v8** serializes the full override block per DIM line
  (lossless round-trip, proof test); v1–v7 dim lines load as all-ByStyle. **DXF**:
  per-dimension overrides are **not** written — the dim exports referencing its
  style (the override-vs-style distinction is a stated native-only gap); the dim
  still round-trips and renders (LibreCAD-verified).
* **No hot-path regression.** Insert ~31 ns; draw calls 4/6; threading unchanged
  (overrides resolve snapshot-side, read lock-free via the selection summary).

## Linetype pattern rendering & LTSCALE (Phase 23)

Dashed/Center/Hidden linetypes now draw as real dash patterns; Continuous is
unchanged. The linetype was already a stored, PR-editable property (Ph12) — this
phase only renders it, with no data-model change.

* **Derived-not-baked, one shared path.** Dashing happens **at snapshot time** in
  `build_render_snapshot`, never in storage (same parametric rule as tessellation).
  A single walker, `core/linetype.cpp::dash_polyline`, takes any point list and emits
  the "on" sub-segments by **arc-length**. A straight line is a 2-point polyline; a
  curve is its tessellated point list — both go through the same walker, so there is
  one dash path for lines, polylines, circles, arcs, and bulged corners. The dash
  phase carries **continuously across vertices**, so curves dash by true arc-length
  (no restart at each tessellation segment, no bunching at joins) and stay even.
* **Patterns** (`dash_pattern`, drawing units, AutoCAD acad.lin proportions ×10 so
  they read at LTSCALE 1 in a tens-of-units drawing): Dashed `[5, 2.5]`, Hidden
  `[2.5, 1.25]`, Center `[12.5, 2.5, 2.5, 2.5]` (long, gap, dot, gap), Continuous
  `{}`. The effective linetype is ByLayer-resolved per entity (`ResolvedProps`); the
  dashes inherit the entity's resolved colour + lineweight and feed the existing
  `(colour, lineweight)` batches, so the thick-line pipeline thickens each dash and
  **draw calls stay bounded** (one draw per colour/lineweight, as before).
* **Zoom-consistent.** Dashing rides the Ph18 zoom-bucket tessellation: as a curve
  refines on zoom the dash pattern is unchanged (it's parameterized by world
  arc-length, independent of segment count). Pan does not re-dash — dashing lives in
  the geom-dirty rebuild, not per-frame; a zoom-bucket change or an LTSCALE change
  re-derives it, a pan does not.
* **LTSCALE (global linetype scale).** `GeometryStore::ltscale_` (default 1.0)
  multiplies every pattern length before dashing. `build_render_snapshot` takes it as
  a parameter (engine passes `store_.ltscale()`). `LTSCALE`/`LTS` command prompts for
  the factor → `SetLtscaleCommand` → `set_ltscale` + a geom-dirty rebuild, so all
  non-continuous entities re-dash live. It round-trips in the native format (**v7**,
  `LTSCALE` header line; v1–v6 load as 1.0) and DXF (`$LTSCALE` header var). DXF
  export also writes an **LTYPE table** (Continuous/DASHED/HIDDEN/CENTER with element
  lengths mirroring `linetype.cpp`) so the dashes render dashed in other CAD apps
  (LibreCAD-verified). Per-entity scale (CELTSCALE) layers on top — see Phase 33.
* **PR gap closed.** Setting an entity's linetype in the Properties palette (Ph22)
  now visibly dashes it — the write path was already there; this phase makes it draw.
* **No regressions.** No entity-struct change (`LineData` 40 / `CircleData` 32
  unchanged; `ltscale_` is one double on the store); insert ~31 ns; draw calls 4/6;
  dense dashed scene (5000 fine circles) ~6.6 ms/frame.

## Per-entity linetype scale — CELTSCALE (Phase 33)

LTSCALE is the drawing-wide scale; **CELTSCALE** is the per-entity multiplier (AutoCAD's
two knobs). The effective dash scale is `LTSCALE × CELTSCALE`, default 1.0 so existing
drawings are unchanged. (This also corrects the MATCHPROP report's "LTSCALE is global"
note: LTSCALE lives on `GeometryStore`, which is the per-document DocState under multi-doc,
so it is drawing-level **per document**, not process-global.)

* **Sparse, cold storage — hot structs unfattened.** Most entities use 1.0, so CELTSCALE is
  NOT a field on `EntityProps`/`LineData` (that would add 8 bytes to every hot struct).
  Instead it is a default-skipping sparse map on the store,
  `std::unordered_map<key, double> celtscale_` keyed by `(kind<<32)|slot`; absent = 1.0,
  set-to-1.0 erases the entry, `remove()`/`clear()` drop it. `sizeof(LineData)`/`EntityProps`
  are unchanged (asserted in tests). It travels capture→undo→clipboard as a top-level
  `celtscale` field on the dashing Add*Commands (Line/Circle/Arc/Polyline), applied in
  `add_command_to_store` via `set_celtscale`.
* **One multiplication, one path.** `scene_snapshot.cpp` computes
  `ltscale * store.celtscale(h)` at the two `dash_polyline` call sites (line + the curve
  lambda) — the single effective-scale point. The plot path (Ph30) uses the same
  `build_render_snapshot`, so a plot honours `LTSCALE × CELTSCALE` with no fork (verified:
  a plot at LTSCALE 0.5 dashes at the same density as the viewport).
* **PR + MATCHPROP.** A universal `PropertyId::Celtscale` descriptor (`PropEditor::Number`,
  `applies` = the dashing kinds) sits between Linetype and Lineweight in the General group;
  it reads/writes the `celtscale` command field via a `requires{x.celtscale}` accessor (the
  same registry mechanism as every other property — no special path). `MatchSlot::Celtscale`
  (universal) lets MATCHPROP's "Linetype scale" toggle copy it across the dashing kinds.
* **Persistence.** Native bumps to **v12**: decoupled trailing `CELTSCALE <kind> <ordinal>
  <value>` records (only non-default values; older files have none → 1.0), so the per-entity
  record formats are unchanged. DXF uses the standard per-entity **code 48**. Both round-trip
  (tested); older files default to 1.0.
* **Scope (honest).** Only line/circle/arc/polyline dash via `dash_polyline`, so CELTSCALE is
  exposed/effective only there. Dimensions, leaders, and block-internal (INSERT) geometry
  render solid today (pre-existing — they don't route through `dash_polyline`), so CELTSCALE
  is not surfaced for them; block-internal dashing (and thus INSERT CELTSCALE) is deferred.
  Splines dash at LTSCALE only (no Add-command/PR path to set their CELTSCALE).

## Properties palette (PR) — framework, multiplicity, per-type registration (Phase 22)

A live, context-sensitive Properties panel (AutoCAD PR) that reflects the current
selection and edits object properties. It is a **binding layer over fields that
already exist** (Ph12 layer/color/linetype/lineweight, Ph20 text fields) — no new
entity capability, no data-model change.

* **Descriptor registry (the single source of truth).** `core/properties_registry`
  holds one table of `PropertyDescriptor`s. Each declares its `PropertyId`, group
  ("General"/"Geometry"/"Text"), label, editor kind, an `applies(EntityKind)` gate,
  and **read**/**write** functions that operate on a captured `Add*Command`. The
  accessors use C++20 `requires`-expressions, so a property "applies to whichever
  command exposes the member" — no per-type enumeration. Adding a type's deep group
  later is *adding rows to this table*; the engine apply path and the UI renderer do
  not change (the anti-switch-bomb lesson from grips).
* **Multiplicity / aggregation (geometry thread).** `summarize_selection(captured)`
  produces a `SelectionSummary`: the type label ("Line" / "3 Texts" / "Mixed (5)"),
  and the field list. A field is shown only if it applies to **every** selected
  entity — so a homogeneous selection gets universal + type fields, a mixed selection
  gets universal only. Each field carries its value plus a **`varies`** flag set when
  the entities disagree. This runs on the geometry thread and is published in the
  snapshot (`selection_summary`), so the **UI never queries the store** — it reads the
  aggregated view the same lock-free way the renderer reads geometry.
* **Generic write-back (one command, one undo group).** Editing any field emits a
  single `SetPropertyCommand{id, value, group}`. `apply_set_property` looks the id up
  in the registry and applies its `write` to **every** selected entity it applies to,
  via capture/erase/recreate as **one undo group** (the `apply_props_change` pattern,
  so layer/other-props/position are preserved; Ctrl+Z restores). PR never mutates the
  store. The pre-Ph22 `SetEntityLayer/ColorCommand` remain for the ribbon combos; the
  registry's universal writes do the same `EntityProps` mutation, so behaviour isn't
  forked.
* **Generic UI renderer.** `ui/properties_panel` is dumb over the field list: it maps
  each `PropEditor` to a widget (number/text entry, layer/linetype/lineweight/justify/
  attachment combos, a ByLayer-or-pick color control, a read-only label, a content
  editor button, a disabled font combo) and emits `(PropertyId, value)` back. `varies`
  shows as **`*VARIES*`**. It rebuilds only when the summary actually changes. Dark,
  non-native (Fusion palette, Ph11). Dockable; **PR** toggles it via a new
  `ViewControl::open_properties()` → MainWindow callback; a 100 ms timer pushes the
  latest summary to the visible panel.
* **Coverage now.** Universal Layer/Color/Linetype/Lineweight on any selection; a
  read-only Geometry group (line length/ends, circle/arc center+radius, text position);
  and the full **Text/MTEXT** group (contents, height, rotation°, justify, width
  factor, line spacing, defined width, attachment, font). Font is a wired read-only
  combo — the single stroke font is the only option today (stated limitation), so the
  field slots a real font system in later without UI change.
* **Staged (Planned, same pattern):** the deep Dimension group (per-element colors,
  arrow type/size, dimstyle overrides) and numeric geometry editing for line/circle/
  arc/polyline/leader. Universal props already cover their color/layer/linetype/
  lineweight.
* **No regressions.** No struct/data-model change (`TextData` 56 / `MTextData` 80 /
  `LineData` 40 unchanged); insert ~33 ns; native/DXF untouched. `selection_summary`
  is interaction metadata (not in the checksum).

## MATCHPROP / MA — match properties source → targets (Phase 32)

MATCHPROP copies one source entity's properties onto N picked targets. It is a thin
workflow over the **Phase 22 descriptor registry** — there is **one property-write path**
and **one family/category source of truth**; MA adds no entity-write code and no table of
its own.

* **The one write path.** A new registry helper `match_properties(source_cmd, target_cmd,
  filter)` walks `kDescs` and, for each enabled+applicable property, calls the **same**
  per-descriptor `read()`/`write()` the PR palette uses. The engine resolves source/target
  via `pick_nearest`, captures them with `capture_entity`, runs `match_properties`, then
  does the standard **capture → write → erase → recreate** as one undo group — identical to
  `apply_set_property`. No SetProperty/PR path is modified (PR's varies/set-all is untouched).
* **Family classification (the small registry extension).** `family_of(EntityKind)` (in
  `entity_handle.hpp`) tags each kind: **SimpleGeometry** (Point/Line/Circle/Arc/Spline),
  **Text** (Text/MText/Leader/MLeader), **Dimension**, **Polyline**, **Insert**, **Hatch**
  (reserved). Each descriptor is tagged with a `MatchSlot` (`match_slot_for(PropertyId)` —
  one switch next to the descriptors): **universal** slots (Color/Layer/Lineweight/Linetype,
  `any_kind`) copy across ANY kinds; **family-scoped** slots (Text, Dimension) copy only when
  `family_of(source)==family_of(target)` AND the descriptor applies to both kinds. Content
  (TextContent), placement (TextRotation), the MTEXT wrap box (MtWidth), and read-only
  geometry are slot `None` — never matched (AutoCAD-clean).
* **ByLayer/ByBlock as state.** Copying is free of resolution: the colour/linetype/lineweight
  descriptors carry `{flag = by_layer, literal}` and `write()` only assigns the literal when
  the flag is clear — so a ByLayer source yields a ByLayer target, never the source's resolved
  colour (Ph12 discipline, preserved automatically).
* **The command.** `MatchPropCommand` (alias **MA**/PAINTER) is pick-based like JOIN
  (`wants_selection()` stays false; clicks arrive as points; the engine resolves entities).
  State machine: source pick → `MatchPropPickSourceCommand` (engine captures the source on
  the geometry thread — the UI never reads the store); then a target loop submitting
  `MatchPropApplyCommand{point, radius, filter, group}` with a **fresh undo group per target**
  (`CommandContext::new_group()`) so each match undoes in reverse. Targets respect the same
  `selectable()` gate (off/frozen/locked excluded); the source itself is skipped.
  **Noun-verb:** running MA with a selection already active uses the first selected entity as
  the source (`MatchPropSourceFromSelectionCommand`, reducing the selection to it) and goes
  straight to the destination loop — the JOIN convenience. **Sub-entity picking:** a dimension
  is pickable by its measured **text** label (the kernel's `closest_point` for a Dimension
  includes the label's bbox, not just the ext/dim/arrow lines), because the text is part of
  the dim entity — so a click on the text resolves to the dimension at both source and target.
* **Settings + cursor (UI).** Typing `S` opens a dark modal (the existing Fusion palette) of
  category checkboxes (Basic: Color/Layer/Lineweight/Linetype, + reserved LTScale/PlotStyle;
  Special: Text/Dimension, + reserved Hatch/Polyline); all on by default, persisted in
  QSettings for the session. The choice is read for every target apply. A drawn paintbrush
  cursor signals match mode while picking. Both reach the command via three `ViewControl`
  hooks (`match_filter`/`match_settings_dialog`/`set_match_cursor`) the `ViewportWindow`
  implements and forwards to the `MainWindow` — the command/geometry layers never touch Qt.
* **Honest model limits (stated).** LTSCALE is a global (not a per-entity property) and plot
  style/hatch are unmodelled, so those Settings toggles are present for AutoCAD parity but
  gate no descriptors (disabled in the dialog). Polyline has no type-specific registry
  descriptor yet. (Leader/MLeader label text props **are now registry-exposed** — see
  "Leader / MLeader labels are text-family" above — so MATCHPROP copies the label
  font/height across the whole text family.) Copying the **dimstyle index** itself would need
  a new registry descriptor (MA copies the per-dim *overrides* the registry exposes); deferred.

## Editable text — double-click & TEXTEDIT (Phase 21)

The text data model was already edit-ready (content is a discrete stored field,
layout computed-not-baked, Ph20). This phase adds only the **interaction** — no
data-model change.

* **One edit command.** `EditTextContentCommand{at, pick_radius, content, group}`
  changes the content of the nearest editable text-bearing entity (TEXT / MTEXT /
  QLEADER label) at `at`. The engine's `apply_text_edit` finds it (by AABB, gated by
  `selectable()` so locked/off/frozen text can't be edited), then **captures the
  entity, changes only its content, and recommits as one undo group** — exactly the
  `apply_grip_commit` pattern, so layer/properties/position are preserved (not a
  delete+recreate) and Ctrl+Z restores the prior string. Layout re-computes from the
  new content at the next snapshot (so an edited MTEXT re-wraps automatically).
* **Double-click gesture.** The snapshot carries `text_edit_targets` — for every
  editable TEXT/MTEXT/QLEADER label, its handle, AABB, anchor, height, multi-line
  flag, and live content. The UI caches these and, on `mouseDoubleClickEvent`,
  hit-tests them (reusing the pick aperture, DPR-aware) without touching the store;
  on a hit it opens an editor pre-filled from the snapshot content. Double-click is
  idle-only, so single-click select and grip-grab are unaffected.
* **Editor UI.** A small **modal popup** (an in-canvas overlay is awkward over the
  QWindow GL surface — stated choice), themed by the app-wide Fusion + dark palette
  (Ph11): a `QLineEdit` for single-line TEXT, a `QPlainTextEdit` (multi-line) for
  MTEXT/QLEADER. On confirm it submits `EditTextContentCommand`; Esc/Cancel changes
  nothing. The UI never touches the store — the edit rides the command queue.
* **TEXTEDIT / DDEDIT (ED).** The scriptable/keyboard path: pick a text entity, type
  the new content, submit the same `EditTextContentCommand` — one code path, same
  one-undo-group commit. Lets a script/AI edit text via a command, not a gesture.
* **No regressions.** No struct/data-model change (`TextData` 56 / `MTextData` 80 /
  `MLeaderData` 96 unchanged); insert ~36 ns; native/DXF untouched (content was always
  stored). `text_edit_targets` is interaction metadata (not in the checksum).

## MTEXT (paragraph text) & QLEADER (editable leaders) (Phase 20)

Two new entities, both **property-bearing** so the next phase's Properties palette
can edit their fields without a rebuild.

* **Shared, stored-not-baked text model.** `MTextBlock` (in the tiny standalone
  `core/mtext_block.hpp`, so commands/IR can use it without pulling in the store)
  holds the **discrete, queryable** fields: insertion `pos`, defined wrap `width`,
  `height`, `rotation`, `width_factor`, `line_spacing`, `attach` (TL..BR), and the
  content range in the shared string pool. **Layout is computed at snapshot time**
  from these fields by the single `text/mtext.cpp::layout_mtext` (greedy word-wrap to
  the width using the stroke-font metrics × `width_factor`, line stacking by
  `line_spacing`, anchoring by `attach`, rotation) — nothing about glyph placement is
  stored. The same function feeds the snapshot, the AABB (`entity_bounds`), the pick
  outline (`native_kernel`), and the grips, so there is **one** text-layout path.
  Per-character inline formatting (bold / mid-string colour or height) is **Planned**,
  not faked; the paragraph-level fields are what the PR phase edits first.
* **MTEXT entity** (`MTextData = MTextBlock + props`, own arena). Command `MT/MTEXT/T`
  picks two corners (insertion + wrap width) then the text. Grips: insertion (move) +
  **width** (drag re-wraps live — the layout follows the field). Selectable by its
  box, layer-aware, erasable, undoable.
* **QLEADER entity** (`MLeaderData`, own arena): leader vertices in the shared
  polyline pool (vertex 0 = arrow tip, last = landing), a dimstyle arrow (reusing the
  dimension arrowhead machinery), and an **owned** `MTextBlock` label. **Association is
  ownership** — the label lives inside the leader, so moving the leader moves the text;
  there is no cross-entity reference to dangle. Command `LE/QLEADER/QL`: arrow → vertices
  (Enter to finish) → annotation. Grips: arrow tip, each vertex, and the text position;
  dragging the landing vertex carries the label with it. The older simple `LEADER`
  entity/command is kept for file compatibility.
* **Persistence.** Native format **v6** adds `MTEXT`/`MLEADER` records (content
  newlines escaped as `\n`); v1–v5 files still load (no mtext/mleader). DXF writes
  standard `MTEXT` group codes (10/20, 40, 41, 71, 50, 1; hard breaks as `\P`) and
  round-trips them; a QLEADER is written as a readable `LEADER` polyline **+** an
  `MTEXT` label — full MLEADER-block fidelity is a **stated gap** (the native format
  preserves the association losslessly; through DXF it returns as a leader line + an
  MTEXT). LibreCAD-verified.
* **Footprint.** `MTextData` 80 B, `MLeaderData` 96 B, each in its own arena; the
  hot `LineData` (40 B) / `DimData` (72 B) are untouched and the insert baseline is
  unchanged (~36 ns/line). Strings share the existing char pool.
* **PR-readiness (next phase).** The Properties palette will expose, per MTEXT/
  QLEADER: content, text height, width factor, line spacing, attachment, defined
  width, rotation, and colour (ByLayer/override) — all already stored as discrete
  fields, with layout recomputed on edit.

## HiDPI / device-pixel-ratio correctness (Phase 19)

Lines rendered correctly on a normal monitor but ~2× too thin on a HiDPI laptop.

* **Root cause.** The GL framebuffer is correctly sized in **physical** pixels
  (`width()*devicePixelRatio()`), but the lineweight density used
  `QScreen::physicalDotsPerInch()/25.4`, which is a **logical** pixel density (Qt
  derives `physicalDotsPerInch` from device-independent geometry). It therefore omits
  the `×dpr`, so on a 2× display every line was half its intended physical thickness;
  fixed-size screen markers (grips, snap glyph, crosshair/pick-box) were undersized for
  the same reason.
* **Fix (renderer owns it, one place).** `ViewportRenderer::set_device_pixel_ratio(dpr)`
  is pushed every frame from `QWindow::devicePixelRatio()`. The effective lineweight
  density is `device_px_per_mm_ × dpr`, and all screen-space marker sizes (grip square,
  snap marker + stroke, crosshair pick-box) are scaled by `dpr`. So a 0.25 mm line — and
  a grip square — are the **same physical size** on a 1× monitor and a 2× laptop;
  AutoCAD's hairline (Ph15) is preserved, now equally thin everywhere. The pick/grab/snap
  apertures are likewise `×dpr` (consistent physical pick tolerance). Default `dpr=1`
  leaves normal monitors and the offscreen harness unchanged; the harness verifies a
  given mm renders ~2× thicker at `dpr=2`.
* **Display change.** Both the DPI and the DPR are pushed every frame from the live
  `QScreen`, so dragging the window between the laptop panel and an external monitor
  self-corrects on the next frame (no explicit screen-change signal needed).

## Dimension text decoration — tolerances, fit classes, prefixes (issue #7)

A dimension could display exactly the measured def-point distance and nothing else. That
invariant is a genuine strength — a Musa CAD dimension cannot lie about the geometry —
but a fabrication drawing has to *qualify* the value: a fit class (`⌀200 H7`), limit
deviations, a bilateral tolerance, `6X` / `TYP` / `REF`, or the boxed basic dimension
ASME Y14.5 requires wherever a feature is located by a position tolerance.

**The invariant is kept exactly.** The value is still `dim_measure(def points)` and is
still never serialised — a `.musa` cannot carry a number that disagrees with the
geometry. Only the decoration *around* it became authorable. Moving a def point still
moves the number, decorated or not (asserted).

**Storage follows the existing shapes.** `DimData` gains a `DimTolerance` (mode + two
deviations) and two `(offset, len)` ranges into the **shared char pool** — TextData's
pattern, not a fat inline buffer, so a long fit-class note costs the cold arena a fixed
16 bytes. `DimData` grows 112 → **152 B**, which is fine (few, cold, its own arena); the
hot `LineData` 40 / `CircleData` 32 / `EntityProps` 8 are untouched and re-asserted.

**One label definition.** `compose_dim_label()` builds the visible text from the measured
value plus the decoration, and is called by **both** `compute_dim_geometry` (which lays
it out) and the DXF exporter (which writes it as the text override) — so what a vendor's
CAD shows can never disagree with what Musa CAD draws. Composition happens inside
`compute_dim_geometry`, which is what makes the decorated text participate in the
dimension's own layout, bounds and selection instead of floating beside it.

Prefix and suffix are ordinary raw strings run through the **same**
`substitute_text_codes` pass TEXT uses, so `%%c200` and `6X` work with no
dimension-specific symbol handling and storage stays raw (derived-not-baked).

The five modes: `Symmetric` → `value ± dev` on one line; `Limits` → the two **limit
values** stacked (50.046 over 50.000 — what a machinist actually reads, not the
deviations); `Basic` → the label boxed to ASME proportions; `Reference` → parenthesised;
`None` → the value alone. `Limits` is the only mode that produces a second line, so
`DimGeometry::label2` is empty everywhere else and consumers draw it unconditionally.

**`dim_label_quad()` is new and is the reason three code paths did not diverge.** Bounds,
pick and (next, #12) the ISO 129-1 fit test all need the label's world rectangle;
pick already had an inline copy and bounds omitted the label entirely, which
under-reported the AABB of any dimension whose text sticks out. One function now serves
all three.

**MATCHPROP: deliberately NOT matchable** (`MatchSlot::None`). A fit class, a limit pair
or a `6X` prefix is *semantics about this feature*, not presentation — painting it onto
another dimension would silently assert something untrue about a different feature. Same
reasoning that already leaves `TextContent` unmatched. The presentation rows (arrow,
colours, text height, precision) stay `MatchSlot::Dimension` as before.

**Persistence.** Native **v15**: three trailing fields on the `DIM` record (mode, upper,
lower) plus a prefix line and a suffix line after it — the strings need their own lines
because they may contain spaces, exactly like TEXT's content line. Detected by **token
count** (34 = v15, 31 = the v8 override block, 16 = pre-v8), the same discriminator the
rest of the format uses; v1–v14 dimensions load undecorated, and the reader does not
swallow the following record looking for a prefix (asserted).

**DXF (honest gap).** The composed, code-expanded label is written into the `DIMENSION`
**text override, group code 1**, so other CAD shows the right thing; a two-line limits
label uses the stacked `\P` form. DXF has nowhere to put the tolerance *semantics*
(mode + deviations), so a re-import returns a text override rather than an editable
tolerance: **the decoration is native-only**, the same gap already documented for
per-dimension overrides. An undecorated dimension writes no override at all, so
pre-existing files export exactly as before.

**Verification.** Numeric assertions on the composed label for every mode, on the
stacked limit *values* (including reversed deviations), on the box enclosing the label
quad with margin on all four sides, on the AABB widening for an overhanging label, and
on decoration surviving capture → recreate (which is what makes undo, move, copy,
grip-edit and the clipboard preserve it). Plus the v15 round-trip
(store → doc → file → doc → store equality), a v14-still-loads case, and the DXF
override. `artifacts/issue-7.pdf` plots one dimension per mode.

## Drafting symbols in the stroke font (issue #9)

The stroke font covered ASCII plus exactly three symbols (`°` `±` `⌀`), so the standard
hole-callout and GD&T characters had to be spelled out (`C'BORE ⌀15 X 8.6 DEEP`) or drawn
as loose line work beside the text — at which point the symbol is no longer part of the
string and has to be re-placed by hand whenever the text moves.

**The whole set now lives in the font**, which is what makes it work uniformly in TEXT,
MTEXT, LEADER and dimension text: those all render through `append_text_segments`, so a
glyph added once appears in every one of them with no per-entity change. Coverage is
listed in `text/stroke_font.hpp`: hole callouts (counterbore/spotface, depth,
countersink), the fourteen GD&T characteristics, the seven material-condition modifiers,
and square / conical taper / slope. The font also has the superscript and subscript digits
(and `+ − ( ) n` as superscripts), the Greek alphabet, and the signs ÷ · − – √ ∞ ≈ ≠ ≤ ≥ ‰
and ← → ↑ ↓. The small digits are the full-size digits squeezed to about half the height at
the top or the bottom of the cell, so they match the letters' stroke. Greek capitals that look
like a Latin capital (Α Β Ε …) use that glyph.

**A missing glyph is drawn as an open box**, never skipped: it advances like any glyph, so it
shows in the plot and counts in the text's extents. `has_glyph()` stays false for it, which is
how `--check` finds it. Control characters and invisible format characters (zero-width space,
soft hyphen, byte order mark) stay blank.

**The monospace invariant is the constraint everything obeys.** One shared advance drives
`text_width`, `layout_mtext`, entity bounds and pick, so a glyph that measured differently
would desynchronise all four. Every symbol is therefore authored on the *same 6×8 cell* at
the *same advance* as the letters — asserted directly (`text_width(symbol) ==
text_width("A")`, and geometry bounded by the cell the letters occupy). Adding glyphs can
never change layout.

**Composition instead of a second alphabet.** Every circle in the font is one shape (the
capital-O outline), reused for circularity, concentricity and as the ring of every circled
modifier; the letter inside `Ⓜ Ⓛ Ⓢ Ⓟ Ⓕ Ⓣ Ⓤ` is the existing capital scaled about the cell
centre. So there is one circle and one alphabet, not three.

**Two glyphs are sampled arcs, not grid points.** The stroke table's parser takes integer
grid coordinates, which is right for straight-edged glyphs but turns "profile of a line"
into a visible peak and "profile of a surface" into a triangle. Those two use a sampled
arc. *This was caught by plotting the symbol sheet and looking at it* — the numeric tests
were perfectly happy with a peak, because a peak is also non-empty geometry at the right
advance.

**Reaching them from a string.** `%%b` counterbore, `%%h` depth, `%%v` countersink join
the existing `%%d`/`%%p`/`%%c` (checked against every taken letter: `d p c o u %` and the
numeric `%%nnn` form). There are far more symbols than free letters, so **`\U+XXXX` became
the general escape and is no longer MTEXT-only** — restricting it there would leave a GD&T
symbol usable in a paragraph but not in a callout or a dimension. That deliberately changed
an existing test, which is called out in its own commit. All of it still runs through the
single `substitute_text_codes` pass at render/layout/measure time, so the entity keeps the
raw string and native + DXF round-trip it byte-for-byte.

**Found on the way: fifteen printable ASCII characters had no glyph at all** — `%` `!` `?`
`$` `&` `@` `[` `]` `{` `}` `^` `_` `` ` `` `|` `~` drew blank with only an advance, so
`50% FULL` plotted as `50 FULL`, while the header claimed "covers ASCII 0x20-0x7E". The old
test iterated a curated subset, which is exactly why it never noticed. They are authored in
the same style and the test now walks the whole printable range.

**Licensing.** Every outline is drawn from the ASME Y14.5 / ISO 1101 symbol *descriptions*
on this project's own grid, in the style of the existing lowercase set. Nothing is traced
from an SHX file, a proprietary font, or any other source, so this adds no third-party
content and no licence-inventory entry.

**Verification.** Numeric assertions per code point (non-empty stroke geometry, exact
monospace advance, geometry inside the letters' own cell, unmapped code points blank but
still advancing) plus the substitution tests; `artifacts/issue-9.pdf` plots the whole set
from `tests/fixtures/symbol_sheet.musa`, where every symbol is reached from a **plain
single-line TEXT** through `\U+XXXX` — so the sheet proves the escape's new reach as well
as the glyphs.

## Raster IMAGE entity (issue #10)

A `.musa` could not embed an image, so a logo in a title block or a shaded pictorial had
to be composited onto the output *after* plotting — meaning it was not part of the
drawing at all.

**This landed as a deliberate slice: the model, the decoder seam, persistence and the
plot path. The GPU/viewport path is deferred** (see below), so an image currently
*plots* but does not yet *display in the viewport*.

### Storage: a definition table, like BLOCKDEF/INSERT

`ImageDef` lives in a table on the store parallel to the layer / dimstyle /
block-definition tables — `{source, bytes, pixel_w, pixel_h, version}` — and `ImageData`
entities hold a definition index plus a transform and an optional clip. Ten placements
of one logo are ten small entities and **one** definition, with one copy of the payload;
`add_image_def` gets-or-adds by payload identity, the same shape `add_layer`/`add_block`
use.

The payload is **either** an external path relative to the drawing **or** base64 bytes
embedded in the file, because the two trade off differently for version control and for
sharing. The format is line-oriented, so the base64 is **chunked across lines** (76
characters, the classic length) and reassembled on read; a corrupt payload **fails the
load** rather than yielding a garbled image.

The clip is stored as **fractions of the image** (0..1, v measured down from the
top-left), not pixels, so it survives the placement being resized or the definition being
re-pointed at a different-resolution file.

### Decoding without Qt in core

`IImageDecoder` is declared in core and speaks only our own `DecodedImage` (RGBA8);
`QtImageDecoder` implements it in the UI layer and is injected via the store. This is
**precisely the `IFontEngine`/`QtFontEngine` seam** — core stays Qt-free,
`test_header_hygiene` stays green, and the headless CLI injects the same decoder as the
GUI. **No image library is vendored**: Qt is already a dependency and decodes
PNG/JPEG/BMP/GIF, so `stb_image` and friends stay out of the build.

A null decoder is **not an error**: the quad still resolves, so bounds, pick, grips and
persistence all work with no decoder at all. Only the pixels are unavailable. That is
asserted directly.

### Pixels never enter the snapshot

The snapshot is copied through the triple buffer on **every publish**, so putting
megabytes of decoded raster in it would wreck the geometry→render handoff. `ImageInstance`
carries only the transform, the clip UVs, the definition index and the definition's
`version` — the version being the cache key that tells a renderer when to re-upload. A
`static_assert` pins its size, with the comment saying why.

Because images emit no line or fill vertices, their quad corners are folded into the
snapshot's bounds explicitly — otherwise an image-only drawing would have **no** bounds
and both ZOOM extents and `--plot --extents` would report nothing to draw.

### One geometry function, as everywhere else

`resolve_image_quad` derives the **clipped** world quad from position, size, rotation and
clip; `resolve_image_uv` returns the matching source region. Snapshot, entity bounds, the
kernel's pick (point-in-quad) and grips all read them, so what is drawn, picked and
bounded cannot diverge.

### External paths are a security boundary

`resolve_image_path` resolves a source against the drawing's directory and **refuses
anything that escapes it**, plus absolute paths outright. A `.musa` is a document that can
be mailed around: a relative source of `../../../../etc/passwd` must not be read just
because a drawing asked for it. The check runs *after* `weakly_canonical`, so it is a
containment test on the resolved path rather than a string test for `..`.

### Plot

The QPainter route draws each image with its transform and clip, rasterised at the
**device's** resolution (a 300 DPI PDF gets 300 DPI pixels). Images are drawn **first**, so
vector geometry always lands on top — an image is a backdrop, and it must never hide a
dimension. A missing external file omits *that image*, not the plot.

Pixels are supplied at paint time through an `ImageSource`, because the snapshot
deliberately does not carry them. `make_store_image_source` backs one with the store's
definition table plus the injected decoder and **caches by definition index**, so plotting
N placements of one logo decodes once.

### Viewport and DXF

Raster images are displayed through `GpuTexture`, the image shaders and a
renderer-side texture cache. The OpenGL backend uses the 4.1-compatible bind-based
texture APIs. The DXF reader and writer support `IMAGE` and `IMAGEDEF`, with the
image dictionary and object handles. These paths are implemented; the original
viewport and DXF deferrals no longer apply.

## GD&T: feature control frames + datum feature symbols (issue #8)

The native entity set had no geometric-tolerancing entity, so a frame had to be
hand-composed from LINE + MTEXT: cell borders, the characteristic symbol drawn stroke by
stroke, divider positions and text centring all computed by the author. The result
carried no semantics — it could not be selected, edited or re-laid-out as a unit, and
cell proportions drifted between frames.

Two new entity kinds, each following the pattern INSERT/Ph28 and Hatch established rather
than inventing one: its own generational arena, `EntityProps`, and **exactly one geometry
function** feeding every consumer.

### The cell list is text, and that is the point

`FcfData` holds an `(offset, count)` view into a shared **cell pool** (the polyline/spline
pattern), and each `FcfCell` is an `(offset, len)` into the **shared char pool** (the
TextData pattern). A cell is therefore just *text*.

**Rejected: per-cell semantic tags** (`Characteristic` / `Tolerance` / `DatumRef` enums
with typed fields). The GD&T *meaning* already comes from two places that exist — the
cell's position (cell 0 is the characteristic) and the symbols the stroke font carries
after issue #9. Adding a parallel type system would have bought validation we were not
asked for, at the cost of a second way to say "⌀" and a much larger format record. An
author types `\U+2316` and gets the position symbol through the *same*
`substitute_text_codes` pass every other text entity uses — no GD&T-specific input mode.

`compute_fcf_geometry` derives borders, dividers, cell rectangles and text positions from
the **effective text height** at snapshot time — cell height `2h`, padding `0.5h` each side
(ASME Y14.5), text centred. Nothing is baked, so a DIMSTYLE edit re-lays out every frame
on the next snapshot and proportions cannot drift. `compute_datum_geometry` likewise
derives the boxed letter, the leader, and the **filled** triangle — which is routed into
the existing fill channel exactly as an arrowhead is, not a new channel.

### Family: folded into Dimension, deliberately

`family_of(Fcf) == family_of(Datum) == EntityFamily::Dimension`.

GD&T shares DIMSTYLE and `DimOverrides` with dimensions, resolved through the same
`apply_dim_overrides` call. Putting it in the Dimension family is what lets MATCHPROP
carry text height and the element colours from a dimension onto a feature control frame —
which is precisely the "GD&T annotation matches the drawing's dimensions automatically"
the issue asks for. **A separate `GdtFamily` was rejected** because it would have blocked
exactly that; this is the same reasoning that kept Leader/MLeader in the Text family.

Family membership does not leak dimension-only rows: the PR descriptors gate on `applies`,
so text height / text colour / line colour broaden to `is_dim_or_gdt`, arrow size to
`is_dim_or_datum` (a frame has no arrowhead), and tolerance mode / text fit stay
dimension-only. Asserted both ways.

### Persistence

**Native v17.** `FCF <cellcount> …` with one **raw** cell string per following line (cells
may contain spaces, so they cannot be tokens — the reason TEXT puts its content on its own
line), and `DATUM …` with the letter on the next line. Both carry the shared 16-field
override block. v1–v16 files simply have no FCF/DATUM records.

**DXF: nothing is written — a stated gap.** AutoCAD's `TOLERANCE` entity carries the frame
as a string with `%%v` field separators plus a dimstyle reference, and that is a real
interop path, but it did not fit this issue's budget. Writing a half-valid TOLERANCE would
be worse than writing none, so GD&T is **native-only** for now and the gap is recorded in
[the earlier deferred-work notes](https://github.com/MusaCAD/MusaCAD/blob/bf479901fecccf3ed92ca2158648fd320156c0b9/docs/TODO.md) rather than papered over.

### A pre-existing bug this surfaced

`GeometryEngine::all_live()` listed only the arenas that existed when it was written — it
**omitted hatches**. It feeds the load-time spatial-index rebuild, `SelectAll` and
`ERASE All`, so a hatch **loaded from a file was never indexed** and could not be picked,
hovered, window-selected or erased. A hatch created in-session worked (`create_indexed`
inserts it directly), which is exactly why it went unnoticed. Fixed here, with a
regression test, because the GD&T arenas would have inherited it identically.

### Verification

`tests/test_gdt.cpp` asserts the derived numbers directly: uniform `2h` cell height,
cells abutting exactly, width tracking the text plus padding, geometry scaling *exactly*
with the text height (nothing baked), one divider per interior boundary, rigid rotation,
code substitution reaching the font's GD&T glyphs, the datum triangle being filled and
squat rather than arrowhead-shaped, override-vs-style resolution, the family/`applies`
matrix, point-in-cell pick, bounds enclosing every drawn point, capture→recreate
round-trip (undo/copy/clipboard), grips, and the v17 round-trip plus a v16 older-version
load.

**Deferred, stated:** DXF TOLERANCE export/import; the Ph11 `ParameterDialog` input
surface for the frame (command-line Q&A is implemented, which is the scriptable half);
editing an existing frame's cell list from the Properties palette (the PR exposes styling,
not the variable-length cell list). All in [the earlier deferred-work notes](https://github.com/MusaCAD/MusaCAD/blob/bf479901fecccf3ed92ca2158648fd320156c0b9/docs/TODO.md).

## DIMCONTINUE / DIMBASELINE (issue #28)

Placement helpers over the **existing** Linear/Aligned types — no new `DimType`, no format
change. They only decide where the next dimension's def points and dimension line go
relative to the previous one, which is all AutoCAD's versions do.

* **DIMCONTINUE** — the new dimension runs from the previous one's `b` to the picked point,
  on the **same** dimension line.
* **DIMBASELINE** — from the previous `a` to the picked point, with the dimension line
  offset perpendicular by the baseline spacing so the stack reads outward.

Both inherit the previous dimension's style *and* its overrides, so a chain looks like one
thing rather than reverting to the style defaults halfway along.

**"The previous dimension" is found by walking the undo log** (`most_recent_dimension()`,
the shape `most_recent_live()` already had) rather than by caching a handle. That means
there is no state to keep in sync, and the chain **follows undo** for free: undo the last
dimension and the next pick continues from the one before it. Asserted.

**A subtlety worth recording**, because it produced a silently wrong result that a test
caught: "which side of the def points does the dimension line sit on" must be measured
along the **perpendicular**. The obvious `line_pt - foot_of_a` is parallel to the dimension
direction *by construction* — the foot IS the projection of `a` onto the line through
`line_pt` along `dir` — so using it offsets the baseline stack *along* the dimension
instead of away from it, and every stacked dimension lands on the same line.

Baseline spacing is derived as **1.5 × the effective text height**, which reproduces
AutoCAD's ISO default (DIMDLI 3.75 mm at 2.5 mm text) without adding a style variable and a
format bump. A real `DIMDLI` field is recorded in [the earlier deferred-work notes](https://github.com/MusaCAD/MusaCAD/blob/bf479901fecccf3ed92ca2158648fd320156c0b9/docs/TODO.md).

Each pick is its **own undo group** (the MATCHPROP target-loop convention), so a
five-dimension chain undoes one dimension at a time rather than vanishing at once.

## STRETCH (issue #24)

The crossing-window modify command: the points **inside** the window move, the rest of
each entity stays anchored. It is what MOVE cannot do — lengthen a slot, widen a bracket,
move a wall — and it had no substitute in the command set.

`stretch_cmd()` sits next to `translate_cmd()` in the engine and is **the** per-kind rule
for "which stored points move". Lines, polylines, leader vertices and hatch loop vertices
move their enclosed points; kinds whose shape is defined by a single point (circle, arc,
text, insert, image, table, GD&T) **move entirely** when that point is enclosed and are
never deformed — AutoCAD does the same, and a circle cannot be stretched.

**Dimensions get the interesting behaviour for free.** A dimension stores def points and
computes its value from them (Ph13/Ph15), so moving an enclosed def point re-measures with
no dimension-specific code in the stretch path at all. Stretching a feature and its
dimension together does the right thing because of a decision made three phases earlier.

`apply_stretch` queries the **same** spatial index every other pick uses, then does
capture → stretch → erase → recreate per entity as **one undo group**, exactly the
`apply_move` shape. An entity whose points are all outside the window is skipped entirely
rather than recreated as a no-op, so the undo log stays clean, and the engine reports what
it actually did through the Ph10.1 status channel instead of the command guessing.

The command asks for the crossing window itself rather than consuming the current
selection. That is both what AutoCAD does and the only thing that can work: "which points
move" is the window's job, and a pre-existing selection cannot express it.

## TABLE entity + TABLESTYLE (issue #22)

Every fabrication sheet carries a bill of materials, a revision block or a hole schedule,
and until now the only way to draw one was LINE + TEXT by hand — which carries no
semantics, cannot be edited as a unit, and lets column widths drift between tables. Same
complaint #8 made about hand-composed feature control frames, same answer.

### Model

`TableData` in its own arena holds the grid shape (`rows`, `cols`, title/header flags),
an insertion point (the **top-left** corner, because that is the corner a drafter places
and the direction rows grow), a rotation and a table-style index — plus `(offset, count)`
views into two shared pools: a **cell pool** and a **size pool** (`cols` widths followed
by `rows` heights). That is the polyline/spline/FCF pattern.

**A cell is text.** `TableCell` is an `(offset, len)` into the shared char pool plus a
span and an alignment — the decision #8 made for GD&T cells, which keeps the record small
and gives cells the existing control-code pass for free (`⌀6.4`, `⌴`, `↧` in the plotted
sheet are just `%%c` and `\U+` escapes).

`TableStyle` lives in a table on the store parallel to the layer / dimstyle /
image-definition tables, carrying the **presentation**: title / header / data text
heights, cell margin, lineweight and colours. The cell contents and the column/row sizes
are the table's own stored data, because those are what the drafter sets per table.

The small value types (`TableStyle`, `TableCell`, `TableCellView`, `CellAlign`) live in
`core/table_types.hpp` so commands and the serializable IR can name them **without**
pulling in the whole `GeometryStore` — which is exactly why `core/mtext_block.hpp` exists.

### Merges

A cell spanning several columns or rows carries the span; the cells it covers carry
`span_cols == 0`, marking them "not drawn, not picked". That keeps the grid row-major and
directly indexable while still allowing merges, and it means the interior grid is drawn by
**emitting only the edges each visible cell owns** rather than drawing the full grid and
erasing — the erase-afterwards approach fights the draw order and leaves seams.

### One geometry function

`compute_table_geometry()` derives the outer border, the interior grid, every cell
rectangle, and every text position and height from the stored sizes plus the style's text
heights. Never baked, so a style edit re-lays out every table on the next snapshot. It
feeds the snapshot, entity bounds, the kernel's pick (`table_cell_at`, which returns the
**cell index** so cell editing has what it needs) and grips.

**Grips:** the insertion point moves the table. Interior column and row grips resize
the adjacent column or row, measured in the table's own frame so a rotated table
resizes along its own axes.

### Persistence

Tables were introduced in native **v20**. `TABLESTYLE` records come first, then a
`TABLE` record with the grid shape, a line of column widths, a line of row heights, and
per cell a `span_cols span_rows align` line followed by the cell text. Native **v51**
escapes line breaks and backslashes in this text so multiline cells round-trip without
changing their contents. Earlier files remain readable; v1–v19 files have no tables.

**DXF tables use ordinary geometry.** The R2000 exporter writes table borders as LINE
entities and each visible line of cell text as TEXT. The shared table layout keeps
merged cells, rotation and text placement consistent with the viewport, plots and
EXPLODE. Converted objects retain the table's layer and paper-space placement, with
its style colors and lineweight. The export result reports this conversion; editable
tables and data links remain available in the native drawing.

Cell text is laid out one line at a time. CR, LF and CRLF separate lines, including
blank lines. Each line follows the cell's horizontal alignment, and the text block
is centered vertically within the stored row height. The plain cell editor preserves
the original raw text when accepted without changes.

## Dimension text: override and position (issues #20, #21)

Two edits a drafter needs on essentially every real sheet, both landing on the same
`compute_dim_geometry` path and both preserving the invariant that makes a Musa CAD
dimension trustworthy: **the value is always measured from the def points.**

### Text override — `<>` (issue #20)

`DimData` gains an override string in the shared char pool (the prefix/suffix pattern
from #7). `compose_dim_label()` — already the single label definition feeding both the
renderer and the DXF text override — expands `<>` to the measured value, so `<> H7`
tracks the geometry while `SEE DETAIL A` deliberately does not.

**Decision: an override produces the WHOLE label.** Prefix/suffix and the
deviation-deriving tolerance modes (Symmetric, Limits) are *not* applied on top of it,
because an author writing the text themselves is not also asking for text to be generated
around it — stacking them would silently produce strings nobody typed. `Basic` (the box)
and `Reference` (the parentheses) **do** still apply: they frame the label rather than
saying anything, and a basic dimension stays basic whatever its text reads.
**Rejected:** applying every mode on top, which makes `<> H7` in Limits mode mean
something no one can predict.

The measurement is still computed either way, so an override can always be inspected
against the geometry and removed — and the PR shows it as an override rather than as the
value. Because the label is composed in the one shared place, the override also feeds the
ISO 129-1 fit (#12) for free: a long override pushes the text outside exactly as a fit
class does.

### Text position (issue #21)

`DimData` gains a `text_offset` in the **label's own frame** (x along the baseline, y
along baseline→cap), applied inside `finish_label()` — the one place `text_pos` becomes
final for every dimension type, so all five types get the feature from a single edit, and
the automatic fit still runs first to choose the derived position the offset is measured
from.

Storing the displacement in the text's frame rather than in world coordinates is what
makes a rotated (e.g. vertical) dimension's label move along its own baseline, and what
lets the offset survive the whole dimension being rotated later.

* **The text grip** is published by `grips_of` at a **sentinel index**
  (`DimData::kTextGripIndex`) deliberately outside the contiguous def-point/foot range, so
  the per-type grip sets can grow without ever colliding with it. `edit_for_grip_drag`
  recomputes the derived anchor and stores the delta, so dragging puts the label exactly
  where the cursor is.
* **A connector leader** is drawn once the label has cleared its dimension line by more
  than 1.5 text heights — ISO 129-1 expects the value to stay visually attached to what it
  measures. A small tidying nudge draws nothing.
* **"Home text"** is the `Text moved` PR row: writing `false` clears the offset, returning
  the label to the derived position. It is a checkbox rather than a numeric field because
  there is no useful way to *type* a displacement — it is a grip drag — but the state must
  be visible and the reset must be undoable.

`DimData` grows 152 → **184 B** (cold arena; `LineData` 40 / `CircleData` 32 /
`EntityProps` 8 re-asserted unchanged). Native **v19**: two trailing fields on the `DIM`
record for the offset plus a third content line for the raw override (it may contain
spaces, so it cannot be a token — the same reason prefix/suffix are lines). Detected by
token count; v1–v18 load with no override and a zero offset, i.e. exactly today's
placement.

## ISO 129-1 narrow-dimension fit (issue #12)

A linear dimension used to place its value unconditionally at the midpoint of the
extension-line feet and draw both arrowheads inside the span. That is routine on a real
drawing: a 15 mm feature plotted at 1:5 leaves a 3.0 mm gap, and "15" at the 2.5 mm text
height ISO 129-1 recommends is — with this font's 0.6 h advance — exactly 2 x 1.5 =
3.0 mm wide. The text cell exactly fills the gap and the first glyph renders in ink
contact with the extension line; every smaller feature on the sheet is worse.

**It has to be a renderer decision, because only the renderer knows the glyph advance.**
That is why it is unworkaroundable from outside the library, and why it belongs in
`compute_dim_geometry` rather than in a command or the UI.

### Two independent tests, four states

The fit runs in `compute_dim_geometry` against the **fully decorated, code-substituted**
label (issue #7's prefix/suffix/tolerance), measured with `text::text_width` — the same
function that emits the glyphs — using the **widest line** when Limits stacks two:

* text fits when `text_width + 2 x gap <= foot_separation`
* arrows fit when `2 x arrow_size + minimum_gap <= foot_separation`

They are resolved **separately**, giving the four states the standard recognises: both
inside, arrows outside with text inside, text outside with arrows inside, both outside.
Collapsing them into one binary would push arrows outside on a dimension whose arrows fit
perfectly well — visible in `artifacts/issue-12.pdf`, where the 8 mm rung keeps its arrows
inside while the value has already moved out.

* **Arrows outside** reuse `append_arrowhead` with the direction **reversed**, so each
  head sits beyond its extension line pointing back in. `along` was already the direction
  parameter, so this needed no signature change and there is deliberately **no second
  arrowhead code path**. The dimension line is extended past each foot by the arrow length
  plus a short stub, so each head has a line to sit on.
* **Text outside** is placed on the dimension line's own extension, past the second
  extension line, clearing the outside arrowhead and stub, then the gap; justification
  switches to Left so it reads away from the feature.

### `text_fit`: style default + per-dimension override

`DimStyle::text_fit` (`TextFit::Auto` / `Inside` / `Outside`) with a `DimOverrides::kTextFit`
presence bit, resolved by the existing `apply_dim_overrides` — so it flows through the
**one** override-first-else-style path with every other field, and reaches the PR as one
more registry row. `Auto` is the default at both levels, so **existing drawings simply
stop colliding** with no author action. It governs the TEXT only; the arrows always follow
their own fit test.

Unlike issue #7's decoration rows, `text_fit` **is** MATCHPROP-matchable
(`MatchSlot::Dimension`): where a value sits when it will not fit is presentation, and
copying it asserts nothing untrue about the target feature.

### Verification

`tests/test_dim_fit.cpp` is a **ladder**: text height fixed at 2.5 mm, foot separations
from 100 mm down to 0.25 mm, and at every rung it asserts — via a separating-axis test on
the convex shapes, which also catches the containment case a naive edge-crossing test
misses — that the label quad intersects **neither extension line nor any arrowhead**, and
that `dim_measure` is unchanged from the inside case. Further cases prove the four states
are reachable independently, that forced `Inside`/`Outside` really do force (including
that forced-`Inside` *does* collide, i.e. the override overrides), that a **vertical**
dimension is fitted in its own frame rather than in world x, and that the fit measures the
**decorated** label (a 14 mm dimension that fits bare goes outside once a fit class widens
it — which is why #12 had to land after #7).

**Deferred, stated:** the short-leader variant of outside text (ISO 129-1 permits the value
on a leader instead of on the dimension line's extension). It did not fall out of this
work cheaply; tracked in [the earlier deferred-work notes](https://github.com/MusaCAD/MusaCAD/blob/bf479901fecccf3ed92ca2158648fd320156c0b9/docs/TODO.md).

## The plot path, and the command line that rides it (Phase 30 + issue #11)

The PLOT feature landed in Phase 30 but was never written up here; this section states
the shape it actually has, and the CLI added on top of it.

### One renderer, several devices

Plotting does **not** go through the GL renderer. It is a second *render context* over
the same snapshot: `ui::paint_plot(QPaintDevice&, snapshot, spec, amin, amax)` walks the
snapshot's colour batches with `QPainter` (vector line/polygon operators, so a PDF is
vectors, not a raster). The **device** is the only thing that varies — `QPdfWriter` for
a PDF, `QPrinter` for a physical printer, `QImage` for the print preview. This is the
"same entity, two render contexts" pattern the screen-vs-plot lineweight rule already
uses: `paint_plot` ignores `ColorBatch::is_text` (the screen-only weight boost) and
honours the entity lineweight in paper millimetres, so on-screen polish never reaches
paper.

Because plotting consumes the **same `build_render_snapshot` output** as the viewport,
every derived-not-baked behaviour comes along for free with no plot-specific code:
linetype dashing at `LTSCALE × CELTSCALE`, hatch fills and line patterns, resolved
ByLayer colours, off/frozen layer skipping, dimension and block resolution, and text
layout. There is no plot fork of any of it.

### Tessellation is tied to the plotted region, not the drawing

`ui::plot_tolerance(amin, amax, paper_w, paper_h)` returns ~0.3 px of chord deviation at
300 DPI **across the area being plotted**. Deriving it from the whole-drawing extents was
the bug it exists to prevent: one piece of stray far-off geometry inflates the extents,
and a circle that fills the picked window then collapses into a visible polygon.

### Many sheets at once: PUBLISH and SMARTPLOT (issue #74)

`core::find_plot_frames` (Qt-free) finds the sheets drawn in a space. It collects the level and
upright lines of the polylines, blocks and loose lines, takes the rectangles they bound, and
keeps the outermost ones that are the sheet. `core::match_paper` finds the paper and the usual
drawing scale at which a frame is a sheet's edge, or its border line with the usual margins.

`ui::PlotDrawing` is a drawing to plot from: a copy of the one in the window
(`BuildPlotSnapshotCommand::copy`) or a file read for the purpose. `ui::layout_sheets` and
`ui::frame_sheets` list its sheets, and `ui::plot_sheets` plots a list of them through
`paint_plot`, off the UI thread. The window (`BatchPlotDialog`), `-SMARTPLOT` and
`--plot --frames` all use these, so they give the same sheets. A sheet too many is seen in the
list and one missing is not, so the search keeps what it is unsure of.

`paint_plot` leaves out what is off the plotted area. Clipping alone would put the whole drawing
into the file once for each of its sheets.

### The CLI (issue #11)

`main()` parses the command line **before constructing any Qt object**
(`musacad::app::parse_cli`, in the Qt-free `musacad_cli` library), which is what lets
`--help`, `--version` and `--check` run with no display, no windowing system and no GL
context. The grammar is what `musacad --help` prints (`app::help_text`), which the wiki's
command-line page reads when it is built.

* **`musacad <file>`** submits the existing `OpenDocumentCommand` — the same
  geometry-thread path `File ▸ Open` uses. **No second load path**, so the fail-safe
  "store untouched on a parse error" rule is inherited rather than reimplemented.
* **`--check`** calls the same `io::load_native`/`io::load_dxf` the engine calls, so the
  validator can never disagree with what opening the file would do.
* **`--plot`** constructs a `QGuiApplication` (never `QApplication`) with the **offscreen**
  platform plugin forced, loads through the same loaders, builds a plot-resolution
  snapshot and calls the same `write_plot_pdf` → `paint_plot`. It never touches the
  renderer and creates no GL context.

**Why offscreen is forced rather than merely defaulted.** An inherited
`QT_QPA_PLATFORM` (a desktop session exports `wayland;xcb`) makes a plot launched from
cron/CI/ssh abort with *"no Qt platform plugin could be initialized"* — the exact
unattended case the option exists for. An explicit `-platform` on the command line still
wins, so the override is a default-for-batch, not a lock.

**What this phase changed structurally** is that the shared pieces became shared. The
tolerance rule and the `QPdfWriter` setup were copy-pasted between `MainWindow` and
`tools/plot_check.cpp`, and the paper table lived privately inside `plot_dialog.cpp`.
`ui::plot_tolerance`, `ui::write_plot_pdf` and `ui::standard_papers` are now single
definitions with both a GUI and a headless caller — which is the point of the issue:
"none of that effort lands back in the product" is fixed by making the product's own
entry points the ones the harness uses.

**Rejected alternative: a separate `musacad-plot` binary.** It would have duplicated
argument handling and drifted from the GUI's plot semantics, and a second shipped
executable is a packaging change on three platforms. One binary that branches on its
mode keeps a single plot path, which is the invariant that matters.

**Windows: two programs.** The installer ships `musacad_app.exe`, the windowed
application the Start menu and the file associations open, and `musacad.exe`, a console
front-end (`src/app/win_launcher.cpp`) that runs `musacad_app.exe` with the same arguments,
hands it the console, waits and exits with its exit code. Windows shells do not wait for a
windowed program: run directly, `musacad_app.exe --check part.musa` returns to the prompt at
once, and `%ERRORLEVEL%` never sees the result. `--plot` there asks Qt for
`offscreen;windows`, so a deployment that lost `platforms\qoffscreen.dll` still plots.
The installer's "Add musacad to PATH" runs `musacad_app.exe --add-to-path` (`src/app/win_path.cpp`).
`musacad.exe` only starts the application: antivirus programs flagged it when it also edited PATH
(#312).

**`--dump-wiki-data` (#84)** writes, as one JSON document, the facts the wiki generates its
reference pages from: the commands (`CommandRegistry::commands()`, with `aliases_of`, the
description, the icon, whether SETVAR knows it, and `opening` -- what it prints when it
starts, the prompt it waits at, or the window it asks for), `system_variable_names()`, the
dimension variables, `help_text()`, the ribbon tab by tab, the Quick Access Toolbar, the
keyboard shortcuts and the keys the drawing area reads itself. So that the data is a fresh
install's and nothing else, the main window is built and never shown, on the offscreen
platform, with settings of its own in a scratch directory; each command is started and
cancelled in a command processor of its own on an empty drawing, against a probe drawing
area that records a window it asks for instead of opening it. Ribbon controls name the
command they start through the `musacadCommand` / `musacadMacro` properties
(`ribbon_layout.cpp`). `tests/cli_check.cmake` runs it with no display and checks the
output's keys.

`scripts/plot_fixtures.sh` plots every drawing in `tests/fixtures/` to `artifacts/` through
`--plot`; a fixture that needs other options carries a `<name>.plotargs` file beside it.

**Verification.** `tests/test_cli.cpp` asserts the parser's outputs directly (it links
the Qt-free `musacad_cli`); `tests/cli_check.cmake` runs the **shipped executable** with
`DISPLAY`/`WAYLAND_DISPLAY` cleared and `QT_QPA_PLATFORM` left as a desktop session sets
it, asserting each exit code (0/1/2/3) and that `--plot` emits a structurally valid PDF
(`%PDF-` signature, `%%EOF` trailer, non-trivial size). PDFs are **not** byte-compared —
that would be flaky; geometry correctness is asserted numerically elsewhere.

## Development history

The early phase completion lists and deferred-work checklist are retained in
[repository history](https://github.com/MusaCAD/MusaCAD/blob/bf479901fecccf3ed92ca2158648fd320156c0b9/docs/ARCHITECTURE.md#build--phase-status).
Use the [roadmap](ROADMAP.md) and issue tracker for current work.

## Dimension text angle and the arc-length leader (issues #56, #57)

`DimData` gains `text_angle` (radians from the x axis; 0 = the dimension's own layout, the
text along its line or upright on an angular arc) and `arc_leader` (an arc-length
dimension's radial leader), and grows 184 → **200 B**. `compute_dim_geometry` applies the
angle in `finish_label`, the one place every type's label becomes final, so the Limits
second line, the basic-dimension frame and the moved-label connector all follow it.
Native **v39**: two trailing tokens on the `DIM` record (40 tokens; 38 is v23), the angle
and the leader flag. DXF writes and reads the angle as group 53 on DIMENSION; the leader
is native only, since an arc-length dimension is exported as an aligned one.

DIMCONTINUE / DIMBASELINE keep a little state on the geometry thread: the dimension
selected to go on from (null = the last one drawn, found by walking the undo log as
before), which of its extension lines, and a stack of what each Add replaced so the
command's Undo can come back to a selected base. DIM runs the existing dimension commands
as sub-commands, forwarding input, hover and selection gestures, so every kind keeps its
own options and preview.

## Editing dimensions already drawn (issue #60)

`DimData` gains `oblique` (radians from the x axis; 0 = square to the dimension line), and
grows 200 → **208 B**. The linear and aligned branch of `compute_dim_geometry` finds each
extension line's foot where a line at that angle from the definition point meets the
dimension line; the measurement still comes from the definition points alone. Native v39
writes it as a 41st `DIM` token (40-token records read as 0), and DXF as group 52.

DIMEDIT, DIMTEDIT and DIMOVERRIDE are one engine command each (`DimEditCommand`,
`SetDimOverrideCommand`) that re-create every dimension they touch from its captured
`AddDimensionCommand` with the change made -- the same path grip edits and DIM aliGn
take -- so one group undoes the lot. DIMTEDIT's point goes through `edit_for_grip_drag`
on the text grip, so moving text from the command line and by dragging agree. DIMSPACE is
DIM Distribute's Offset with Auto (twice the base's text height) and 0 (aliGn). DIMCENTER
adds plain lines, as AutoCAD does.

## Point display, limits and lengths as typed (issues #40, #65, #81)

PDMODE / PDSIZE and the limits live in `GeometryStore` beside FILLMODE, are set by
`SetPointDisplayCommand` and `SetLimitsCommand`, and reach the UI in the render snapshot,
which the main window hands to the command processor each tick (as it does the units).
Native **v40** writes them as two records after `FILLMODE`: `POINTMODE <mode> <size>` and
`LIMITS <minx> <miny> <maxx> <maxy> <on>`; v39 files read the defaults (a dot, 0,0 to
420,297, checking off). DXF writes and reads `$PDMODE`, `$PDSIZE`, `$LIMMIN`, `$LIMMAX`,
`$LIMCHECK` and `$FILLMODE`, and the units (`$INSUNITS`, `$LUNITS`, `$LUPREC`, `$AUNITS`,
`$AUPREC`, `$ANGDIR`, `$ANGBASE`, `$MEASUREMENT`).

`build_render_snapshot` turns each point into marker segments for any PDMODE other than 0
and 1 (a circle as a 24-segment polygon, a square as four lines), added to the line batch
in the point's colour; half the marker is PDSIZE / 2, or for PDSIZE ≤ 0 a size from the
pick tolerance, so it stays the same on screen.

The limits are checked in `read_point`, the one place every point prompt goes through, so
no command needs to know. `units::parse_length_text` (fractions and feet-and-inches, a
foot being twelve drawing units) is the fallback in both number parsers, so every length
and coordinate prompt takes it. MULTIPLE holds the command it repeats through
`CommandContext::make_command` and forwards input, hover, selection and freehand to it.

## DIMJOGLINE and the editing commands of issue #55 (v40)

`DimData` gains `jog` (0..1 along a linear or aligned dimension's line, from the first
extension line; negative: none) and grows 208 → **216 B**; the native `DIM` record carries
it as a 42nd token (41-token records read as no jog). `compute_dim_geometry` draws the line
in pieces round a zigzag one and a half text heights tall; `dim_line_feet` gives DIMJOGLINE
the line to place it on. The value is a fraction of the line, so moving, rotating and
mirroring a dimension keep it.

DIMINSPECT adds `inspect` (0 none, 1 Round, 2 Angular, 3 unframed) and two char-pool ranges
for the label and the inspection rate, taking `DimData` to **240 B**; `DimTextParts` carries
the two strings to `compute_dim_geometry`, which puts them either side of the value two
spaces apart -- one label line, so the fit and the text gap treat the three as one -- and,
once the text is placed, draws the frame and a divider in each gap as dimension-line
geometry (picked, bounded and plotted with the dimension). The `DIM` record's 43rd token is
the frame; when it is not 0 the label and the rate follow the override line. The Inspection
Dimension window is `ViewControl::dim_inspect_dialog` (synchronous: 1 OK, 0 cancelled, -1 no
window, and the command line asks).

An ordinate dimension measures from its own `origin` (v41, DXF code 10 -- the UCS origin
AutoCAD measured from, or QDIM's datumPoint), which takes `DimData` to **256 B**. Moving,
rotating, scaling and mirroring carry the origin with the other definition points, so the
value stays; a stretch moves it when it is in the window. A `DIMORIGIN x y` record follows
the `DIM` record when the origin is not 0,0. A DXF ordinate whose 10 is its 14 (as Musa CAD
wrote them before) measures from 0,0. (With the 16-byte `EntityProps`, `DimData` is **272 B**.)

TABLESTYLE: the store keeps `current_table_style_` beside the table-style table (PURGE and
delete leave the current one alone; clearing the store resets both), saved as the native
`CURTABLESTYLE` record when not Standard. `TableStyleCommand` adds, modifies, sets current
and deletes by name; the snapshot publishes the styles and the current index, which the
main window hands to the command processor for TABLE's Style option and default.

CHANGE needs to know which kinds are selected before it asks the text and block prompts:
the viewport sets a bit per `EntityKind` from the published selection, and the main window
hands it to the command processor with the selection count (`selection_kinds()`; all bits
when not known). FLATTEN, CHANGE and HATCHEDIT's recreate Boundary are engine commands over
the selection, one undo group each.

## UCS (issue #173)

A `Ucs` is an origin and an angle in the plane (`core/ucs.hpp`). The store keeps the current
one and the named ones; the drawing itself stays in world coordinates. The command layer
turns what is typed: `parse_coordinate` takes the UCS, and `CommandProcessor::constrain`
snaps, tracks and holds ORTHO in its axes. Everything a command gets from a pick, an object
snap or another command's answer is a world point already (`input_in_world`). Commands that
stand something up (RECTANG, TEXT, DIMLINEAR) add `ctx.ucs().angle`.

A horizontal or vertical dimension in a turned UCS is a linear dimension with that direction.
An ordinate dimension keeps the UCS origin and, in `oblique`, its angle (DXF 51).
Native records: `UCS x y angle [name]`, without a name for the current one. In DXF: `$UCSORG`,
`$UCSXDIR`, `$UCSYDIR`, `$UCSNAME` and the UCS table.

## Languages of the interface (issue #179)

- `translations/musacad_<code>.ts` holds a language. `cmake/Translations.cmake` compiles the
  files with `lrelease` into the program's resources, together with Qt's own `qtbase` texts.
- The windows mark their texts with `Text::tr()` (`ui/translate.hpp`).
- The engine and the commands do not use Qt and keep speaking English. `shown()` translates a
  message where the window displays it: `tools/messages.py` reads their sources and lists every
  message, a value in it as `%1`, and `shown()` finds the form a message has and puts its values
  into the translation. A message it does not know stays in English.
- `answer()` turns a typed option into the English one by its place in the prompt's brackets.
  Commands, scripts, macros and the crash report therefore only ever see English.
- Settings and workspaces keep the English names of tabs, panels and tools, so they survive a
  change of language.
- `MUSACAD_LANGUAGE` sets a language for one run. `MUSACAD_SELFTEST=language` checks the values
  and the options in every language.

## Parametric constraints (#70)

`core/constraints.{hpp,cpp}` knows nothing of the store: a constraint names parts of objects
(`ConstraintRef`: an object number, a point or a curve of it), the objects are plain numbers
(`ConstrainedShape`), and `solve_constraints` moves them the least way that makes every residual
zero (damped least squares, with the parts just edited held back). Expressions, AUTOCONSTRAIN's
search and the marks' places are there too.

`core/constraint_engine.cpp` joins it to the drawing. Objects go by `EntityProps::field_id`, which
stays with an object through edits, undo and saving. After every command `keep_constraints` looks
at the undo items the command added: the constrained objects among them are held, what hangs
together with them is solved, and the changed objects are replaced in the same undo step. An
object that is gone takes its constraints along; one that became another kind (a circle trimmed
to an arc) keeps those whose point or curve is still there. A change to the set itself is an undo
item too (`ChangeConstraintsCommand`). A dimensional constraint is shown by an ordinary dimension
whose text is `name=<>`; typing over the text or erasing the dimension changes the constraint.

A spline is a `ConstrainedShape` of its control points, with its degree and knots, only when it
starts and ends at its end control points (a clamped one). It has two points, its ends, and no
curves, so only point constraints and Smooth take it. Smooth (`ConstraintKind::Smooth`, a
spline's end and the end of another spline, line, arc or polyline) has four residuals: the ends
meet (2), the directions they leave in are opposite, and the signed curvatures seen from the joint
add up to zero. The last two are weighed by a length of the objects, as they were before the solve, so
that every residual is a length and no curve meets them by shrinking. When a held spline has to
join a line, an arc or a polyline that cannot bend as it does, the solver holds the other curve
and the spline bends (`splines_give_way`). Native v53 has kind 18 for it.

In DXF the constraints are not AutoCAD's `ACAD_EVALUATION_GRAPH` and `AcDbAssoc*` objects (their
layout is not in Autodesk's DXF reference). The objects they name carry `MUSACAD` XDATA
(`OBJECT`, their `field_id`), and the set is an `XRECORD` called `MUSACAD_CONSTRAINTS` in the
named object dictionary. Records that name an object that is not there are dropped on reading.
