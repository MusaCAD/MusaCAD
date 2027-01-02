// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <chrono>
#include <cstdint>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>

#include <vector>

#include "musacad/core/osnap.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/image_decoder.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/region.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/core/block_boundary.hpp"
#include "musacad/core/spatial_grid.hpp"
#include "musacad/core/text/text_codes.hpp"
#include "musacad/core/threading/jthread.hpp"
#include "musacad/core/threading/mpsc_queue.hpp"
#include "musacad/core/threading/triple_buffer.hpp"

namespace musacad::core {

namespace io {
struct DocDimRef;
struct DocHatchRef;
} // namespace io

class IFontEngine;

/// Owns the geometry thread and everything it owns: the SoA GeometryStore, the
/// kernel, the inbound command queue, and the outbound snapshot triple buffer.
/// Producers (UI/command threads) call submit(); the render thread calls
/// consume_snapshot()/snapshot(). The worker runs on a std::jthread and is
/// stopped cleanly via its stop_token; no detached threads, no manual join
/// races (the destructor stops and joins).
/// A copy as it goes to the system clipboard (COPYCLIP / CUTCLIP / COPYBASE): the copied
/// objects as a native drawing (another Musa CAD window pastes them from it), their drawn
/// geometry for a picture (other applications paste that), and their bounds. `serial`
/// counts copies.
struct ClipboardExport {
    std::uint64_t serial = 0;
    std::string native_text;
    RenderSnapshot drawing;
    Vec2 lo{};
    Vec2 hi{};
    Vec2 base{}; ///< where a paste puts the point it lands on (COPYBASE's, else `lo`)
    std::size_t count = 0;
};

class GeometryEngine {
public:
    GeometryEngine() = default;
    ~GeometryEngine() { stop(); }

    GeometryEngine(const GeometryEngine&) = delete;
    GeometryEngine& operator=(const GeometryEngine&) = delete;
    GeometryEngine(GeometryEngine&&) = delete;
    GeometryEngine& operator=(GeometryEngine&&) = delete;

    /// Injects the font engine used to render/measure outline (TTF/OTF) text. Must be set
    /// before start() (read on the geometry thread; not changed afterwards). Null = stroke
    /// font only. The engine is owned by the caller (the UI layer). Stored on the
    /// GeometryStore so render/bounds/pick/grips all reach the same metrics (no fork).
    /// The raster decoder (owned above core; the UI's QtImageDecoder). IMAGEATTACH needs
    /// it for the pixel size; every document's store gets it, like the font engine.
    void set_image_decoder(const IImageDecoder* decoder) noexcept {
        image_decoder_ = decoder;
        store_.set_image_decoder(decoder);
    }
    /// Called on the geometry thread after every copy to the clipboard (the host puts it on
    /// the system clipboard). Set before start().
    void set_clipboard_listener(std::function<void(const ClipboardExport&)> listener) {
        clipboard_listener_ = std::move(listener);
    }
    void set_font_engine(const IFontEngine* engine) noexcept {
        font_engine_ = engine;       // remembered so every NEW document's store gets it too
        store_.set_font_engine(engine);
    }

    /// Launches the geometry worker thread (idempotent).
    void start();

    /// Requests stop and joins the worker (idempotent; also called by dtor).
    void stop() noexcept;

    /// Enqueues a command for the geometry thread (any producer thread).
    // Not inline: Command has some 240 alternatives, and the code that moves and destroys one
    // would be repeated at every call. MSVC ran out of memory on that.
    void submit(Command command);

    /// Render-thread side: tries to swap in the latest published snapshot.
    /// Returns true if a newer snapshot became available.
    bool consume_snapshot() noexcept { return snapshots_.acquire(); }

    /// The most recently consumed snapshot (valid until the next consume).
    [[nodiscard]] const RenderSnapshot& snapshot() const noexcept {
        return snapshots_.read_buffer();
    }

    /// Total number of snapshots published so far (monotonic). For tests/metrics.
    [[nodiscard]] std::uint64_t published_version() const noexcept {
        return version_.load(std::memory_order_acquire);
    }

    /// The dedicated fine-tolerance snapshot built by BuildPlotSnapshotCommand (for
    /// PLOT/print). Stable after `plot_snapshot_version()` bumps until the next request;
    /// the geometry thread only writes it inside that command handler.
    [[nodiscard]] const RenderSnapshot& plot_snapshot() const noexcept { return plot_snapshot_; }
    /// The copy of the drawing BuildPlotSnapshotCommand::copy asked for, by the same rule. It is
    /// handed over: the engine doesn't keep a second drawing in memory.
    [[nodiscard]] std::shared_ptr<const GeometryStore> take_plot_copy() { return std::move(plot_copy_); }
    /// The objects that were selected when the copy was taken (BuildPlotSnapshotCommand::selection).
    [[nodiscard]] std::vector<EntityHandle> take_plot_selection() { return std::move(plot_selection_); }
    [[nodiscard]] std::uint64_t plot_snapshot_version() const noexcept {
        return plot_version_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool running() const noexcept { return worker_.joinable(); }

private:
    // An undo/redo group is one command invocation's worth of entity changes.
    // Each item is either a creation (undo removes it, redo recreates it) or an
    // erasure (undo recreates it, redo removes it); a group may mix both, which
    // is how MOVE/MIRROR/TRIM (erase originals + create results) are one
    // undoable step. `data` is the Add* command that recreates the entity;
    // `handle` is its current live handle (null when removed).
    struct Item {
        Command data;
        EntityHandle handle;
        bool is_create = true;
        /// The object's own handle (EntityProps::handle) when the item made it: undo and redo
        /// give it back to the object they make again, though `data` has none of its own.
        std::uint64_t object = 0;
    };
    struct Group {
        std::uint64_t id = 0;
        std::vector<Item> items;
    };

    // --- multi-document ----------------------------------------------------
    // The HEAVY per-document state. The ACTIVE document's heavy state lives in the
    // engine's live members (store_, grid_, undo_, ... below) so all 30+ phases of
    // single-document code is untouched; INACTIVE documents park their heavy state here
    // (moved in/out on switch -- GeometryStore/SpatialGrid are movable). Display
    // metadata (id/name/path) lives in DocMeta, kept for every document at all times.
    /// An in-place block edit (REFEDIT .. REFCLOSE): which definition, the reference
    /// as it was (re-created on close), the model-space working set, and which of
    /// those were added by REFSET (kept as ordinary objects on Discard).
    struct RefEditSession {
        bool active = false;
        std::uint16_t block = 0;
        AddInsertCommand insert;
        std::vector<EntityHandle> working_set;
        std::vector<EntityHandle> added;
        bool bedit = false;                ///< the Block Editor's session (BEDIT)
        std::vector<EntityHandle> hidden;  ///< what BEDIT hid, shown again at BCLOSE
        DynamicBlock dynamic;              ///< the block's parameters, as they are edited
        std::size_t state = 0;             ///< the current visibility state
        std::vector<EntityHandle> state_hidden; ///< what it hides
    };
    /// LAYERP: the layer settings before a change to them, and the current layer's name.
    struct LayerpState {
        std::vector<Layer> layers;
        std::string current;
    };
    struct DocState {
        GeometryStore store;
        SpatialGrid grid;
        std::vector<Group> undo;
        std::vector<Group> redo;
        std::vector<EntityHandle> selection;
        RenderSnapshot geom_cache;
        bool geom_dirty = true;
        std::uint64_t geom_version = 0;
        bool dirty = false;
        std::uint64_t document_version = 0;
        bool has_pending_dim = false;
        DimData pending_dim{};
        std::uint64_t pending_dim_version = 0;
        bool grip_active = false;
        EntityHandle grip_handle{};
        RefEditSession refedit;
        std::uint32_t grip_index = 0;
        Vec2 grip_pos{};
        GeometryStore grip_preview_store;
        std::vector<std::pair<Vec2, Vec2>> stretch_windows;
        std::vector<std::vector<Vec2>> stretch_polygons;
        std::vector<EntityHandle> stretch_windows_sel;
        bool stretch_preview_active = false;
        Vec2 stretch_preview_delta{};
        bool transform_preview_active = false;
        TransformPreviewCommand transform_preview{};
        EntityProps current_props{};
        std::vector<EntityHandle> previous_selection;
        std::vector<Command> oops;
        bool pickstyle_hatch = false;
        double current_celtscale = 1.0;
        bool timer_on = true;
        double timer_seconds = 0.0;
        // Kept with the drawing across tab switches: the layers LAYISO turned off (for
        // LAYUNISO) and DIMLAYER.
        std::vector<std::uint16_t> layiso_off;
        std::optional<std::uint16_t> dim_layer;
        std::vector<LayerpState> layerp;
    };
    std::unique_ptr<DocState> block_test_editor_; ///< editor parked while BTESTBLOCK runs
    struct DocMeta {
        std::uint64_t id = 0;
        std::string name;      ///< tab display name ("DrawingN" or a filename)
        std::string path;      ///< native file path ("" = untitled)
        bool is_dxf_path = false;
        std::uint64_t disk_stamp = 0; ///< io::file_stamp of `path` as last opened or saved
        bool read_only = false;       ///< saved only under another name
        std::string folder;         ///< a drawing without a path: where its relative references start
        std::size_t autosaved = 0;  ///< hash of the copy AutosaveCommand wrote (0: none)
        bool autosave_current = false; ///< parked and unchanged since that copy
    };
    // Park the active document's live heavy state into `d` (move); restore it from `d`.
    void park_active(DocState& d);
    void load_active(DocState& d);
    // Reset the live members to a fresh empty document (used by NewDocument + Create).
    void reset_active_state();
    void create_document(const std::string& name); // new tab, activated
    void switch_document(std::uint64_t id);
    void close_document(std::uint64_t id);
    void open_into_new_tab(const Command& command); // OpenDocument with new_tab
    void autosave(const std::string& folder);
    void autosave_one(DocMeta& meta, const GeometryStore& store, bool dirty);
    void forget_autosave(DocMeta& meta); // removes the copy, once saved or closed
    [[nodiscard]] std::string active_folder() const; // "" for a drawing never saved
    std::string autosave_folder_;
    std::uint64_t saves_handled_ = 0;
    std::uint64_t sync_id_ = 0;
    std::uint64_t file_errors_ = 0;
    std::shared_ptr<const std::vector<SpellText>> spell_texts_;
    std::uint64_t spell_id_ = 0;
    std::shared_ptr<const std::vector<std::vector<std::string>>> extract_rows_;
    std::uint64_t extract_id_ = 0;
    void apply_spell_texts(const SpellTextsCommand& c);
    std::shared_ptr<const FieldObject> field_object_;
    std::uint64_t field_object_serial_ = 0;
    std::set<std::uint16_t> given_numbers_; ///< EntityProps::field_id given this session
    void apply_field_object(const FieldObjectCommand& c);
    EntityHandle text_edited_; ///< the object edit_texts is at
    [[nodiscard]] std::size_t doc_index(std::uint64_t id) const; // SIZE_MAX if absent

    std::vector<DocMeta> doc_metas_;                       // all open docs, in tab order
    std::unordered_map<std::uint64_t, DocState> parked_;   // heavy state of INACTIVE docs
    std::size_t active_idx_ = 0;                           // index into doc_metas_
    std::uint64_t next_doc_id_ = 1;                        // monotonic document id
    std::uint64_t doc_name_counter_ = 0;                   // monotonic "DrawingN" sequence
    const IFontEngine* font_engine_ = nullptr;            // applied to every new doc's store
    const IImageDecoder* image_decoder_ = nullptr;        // likewise
    /// Embedded image payloads shared with the renderer by pointer (RenderSnapshot::
    /// image_defs), re-made only when a definition's version changes.
    struct ImageBytesSlot {
        std::shared_ptr<const std::vector<std::uint8_t>> ptr;
        std::uint32_t version = 0;
    };
    std::vector<ImageBytesSlot> image_bytes_cache_;
    void publish_image_defs(RenderSnapshot& buf); ///< what its images show, and the drawing's folder

    void run(threading::stop_token token);
    void apply(const Command& command);
    void apply_one(const Command& command); ///< apply() without the LAYERP bookkeeping
    void rebuild_and_publish();

    // --- store + index maintenance (kept in lockstep) ---
    EntityHandle create_entity(const Command& add_command);  // store add only
    EntityHandle create_indexed(const Command& add_command); // store add + grid insert
    /// Makes an object of the history again (undo, redo) with the handle it had.
    EntityHandle recreate_indexed(const Item& item);
    std::uint64_t recreate_handle_ = 0; ///< the handle create_entity gives a new object, when not 0
    void remove_indexed(EntityHandle handle);                // grid remove + store remove
    [[nodiscard]] Command capture_entity(EntityHandle handle) const;
    [[nodiscard]] EntityHandle most_recent_live() const;
    [[nodiscard]] std::vector<EntityHandle> all_live() const;
    /// Every live entity of `store`, in the order all_live() lists them.
    [[nodiscard]] static std::vector<EntityHandle> all_live_in(const GeometryStore& store);
    [[nodiscard]] EntityHandle pick_nearest(Vec2 world, double radius) const;
    /// True if the entity may be picked/selected/modified: its layer is on, not
    /// frozen, and not locked. Off/frozen aren't drawn; locked is drawn but inert.
    [[nodiscard]] bool selectable(EntityHandle h) const;

    // --- undo/redo ---
    void push_create_item(std::uint64_t group, EntityHandle handle, Command data);
    void push_erase_item(std::uint64_t group, EntityHandle erased, Command data);
    void do_undo_group();
    void remap_history_handle(EntityHandle from, EntityHandle to, Group& in_flight);
    void do_redo_group();
    void do_undo_op();

    // --- selection ---
    [[nodiscard]] bool sel_contains(EntityHandle h) const;
    void sel_add(EntityHandle h);
    void prune_selection();
    void select_window(Vec2 min, Vec2 max, bool crossing, bool additive, bool announce,
                       bool remove = false);
    void sel_remove(EntityHandle h);
    /// Every selectable object within `radius` of `world`, nearest first (selection cycling).
    [[nodiscard]] std::vector<EntityHandle> pick_all(Vec2 world, double radius) const;
    /// The "Select objects:" answers of issue #46. `select_where` is the shared loop: every
    /// selectable object `hit` accepts goes into (or, with `remove`, out of) the selection,
    /// and the count is announced AutoCAD's way. Returns how many matched.
    std::size_t select_where(const std::function<bool(EntityHandle)>& hit, bool remove, bool announce);
    void announce_found(std::size_t matched, std::size_t before, bool additive, bool remove,
                        bool announce);
    void remember_selection_step(); ///< for Select objects: Undo
    [[nodiscard]] bool entity_hits_polygon(EntityHandle h, const std::vector<Vec2>& poly,
                                           bool crossing) const;
    [[nodiscard]] bool entity_hits_fence(EntityHandle h, const std::vector<Vec2>& fence) const;
    void select_preview(const SelectPreviewCommand& c);
    void select_similar(std::uint32_t mode);
    void select_filter(const SelectFilterCommand& c);
    void apply_isolate(std::uint8_t mode);
    void apply_oops(std::uint64_t group);
    void apply_group_edit(const GroupEditCommand& c);
    void list_groups();
    /// Does `h` satisfy a box selection? `crossing` = any part inside or touching the
    /// box; otherwise every point must be inside. THE box test, shared by window
    /// selection and by STRETCH's "was this object crossed by the window" decision, so
    /// the two can never disagree about what a crossing window caught.
    [[nodiscard]] bool entity_hits_rect(EntityHandle h, Vec2 mn, Vec2 mx, bool crossing) const;
    [[nodiscard]] static bool hits_rect(const GeometryStore& store, EntityHandle h, Vec2 mn, Vec2 mx, bool crossing);
    /// The crossing windows on record are only meaningful for the selection they built.
    void note_selection_for_windows() { stretch_windows_sel_ = selection_; }
    void forget_stretch_windows() {
        stretch_windows_.clear();
        stretch_polygons_.clear();
        stretch_windows_sel_.clear();
    }

    // --- cross-document clipboard (Phase B) ---
    // In-process, app-global clipboard (NOT per-document, so a copy survives switching /
    // closing the source). Self-contained: it snapshots the source document's named
    // tables so paste can remap layer/dimstyle/block references by NAME into the target.
    struct Clipboard {
        std::vector<Command> items;        // captured entities (Add* commands)
        std::vector<Layer> src_layers;     // source layer table (index -> Layer)
        std::vector<DimStyle> src_dimstyles;
        std::vector<BlockDef> src_blocks;
        std::vector<std::string> src_fonts; // source font table (index -> name)
        std::vector<ImageDef> src_image_defs; // source raster definitions (index -> def)
        std::vector<LinetypeDef> src_linetypes; // source loaded linetypes (value - 4 -> def)
        Vec2 base{};                       // reference point (selection AABB min, or COPYBASE's)
        bool has = false;
        std::uint8_t src_insunits = 0;     // the source drawing's INSUNITS (a paste scales by it)
        double src_annotation = 1.0;       // and its annotation scale's factor
    };
    Clipboard clipboard_;
    /// The clip's objects in a scratch store of their own, on their source tables, moved by
    /// `offset` (and scaled by `factor` about `about`): what the system clipboard and the
    /// paste preview are made from.
    void fill_store_from_clipboard(GeometryStore& out, Vec2 offset, double factor = 1.0, Vec2 about = {}) const;
    /// What a paste scales the clip by: its drawing's units into this drawing's (INSUNITS).
    [[nodiscard]] double paste_factor() const;
    bool apply_paste_document(const PasteDocumentCommand& c); ///< false: nothing was pasted
    void apply_module_edit(const ModuleEditCommand& c);
    void apply_trim_path(const TrimPathCommand& c);
    bool paste_preview_active_ = false;
    Vec2 paste_preview_at_{};
    /// What the last TRIM pick did, for Quick mode (an untrimmable pick deletes the object).
    enum class TrimOutcome : std::uint8_t { None, Trimmed, NoEdge, Whole };
    TrimOutcome trim_outcome_ = TrimOutcome::None;
    /// What a TRIM pick would do, worked out without changing anything: the object, the
    /// pieces that stay, and the part that goes as a chain of points (the hover preview).
    struct TrimPlan {
        EntityHandle h{};
        TrimOutcome outcome = TrimOutcome::None;
        std::string message;
        std::vector<Command> pieces;
        std::vector<Vec2> removed;
    };
    bool plan_trim(Vec2 pick, double radius, TrimPlan& out) const;
    /// What an EXTEND pick would add, as a chain of points (the hover preview).
    bool plan_extend_preview(Vec2 pick, double radius, std::vector<Vec2>& added) const;
    // TRIM / EXTEND's hover preview: the part that would go, or be added, at the cursor.
    bool trim_preview_active_ = false;
    /// HATCH's pick preview (#41): the area at the cursor, traced again only when the cursor
    /// leaves it or the drawing has changed since (`hatch_preview_version_`).
    bool hatch_preview_active_ = false;
    std::vector<std::vector<Vec2>> hatch_preview_loops_;
    std::uint64_t hatch_preview_version_ = 0;
    TrimPreviewCommand trim_preview_{};
    bool fillet_preview_active_ = false;
    FilletPreviewCommand fillet_preview_{};
    // TRIM / EXTEND's chosen cutting edges (SetTrimEdgesCommand): none chosen = every
    // object. An edge that is itself trimmed or extended passes the role to its pieces;
    // undo's remap brings it back under its new handle.
    std::vector<EntityHandle> trim_edges_;
    bool trim_edges_set_ = false;
    bool trim_edge_extend_ = false; ///< Edge=Extend: lines and arcs count extended
    /// What the commands keep about the active drawing -- handles and layer indices of its
    /// own (TRIM's edges, the DIMCONTINUE chain, DIMLAYER, the layer tools' undo, LAYISO's
    /// off-list) -- forgotten whenever a different drawing becomes active or is loaded.
    void forget_document_state();
    [[nodiscard]] bool is_trim_edge(EntityHandle c) const;
    /// The edges to look at beyond the neighbourhood (Edge=Extend reaches anywhere).
    [[nodiscard]] std::vector<EntityHandle> trim_edge_list() const;
    void note_trim_pieces(EntityHandle original, const std::vector<EntityHandle>& made);
    /// Edge=Extend: where `h` crosses the extensions of the line and arc edges.
    void implied_crossings(EntityHandle h, std::vector<Vec2>& out) const;
    /// Where `h` crosses construction lines and rays (not in the spatial index: no box),
    /// and, when `h` is one, where it crosses everything.
    void xline_crossings(EntityHandle h, std::vector<Vec2>& out) const;
    /// EXTEND's boundaries on a whole circle (an arc, or a polyline's arc end, growing
    /// round it): every crossing with the edges, construction lines and rays included.
    void circle_boundary_hits(EntityHandle self, Vec2 centre, double r, std::vector<Vec2>& out) const;
    /// ... and on a whole ellipse.
    void ellipse_boundary_hits(EntityHandle self, const EllipseData& whole, std::vector<Vec2>& out) const;
    // The layer tools: what LAYOFF / LAYFRZ's Undo restores, and what LAYUNISO turns back
    // on (the layers the last LAYISO turned off).
    void apply_layer_tool(const LayerToolCommand& c);
    struct LayerToolStep {
        std::uint16_t index = 0; ///< the layer
        Layer before;            ///< its state before the step
        std::uint64_t group = 0; ///< the run (LAYOFF / LAYFRZ) that took it
    };
    std::vector<LayerToolStep> layer_tool_undo_;
    std::vector<std::uint16_t> layiso_off_;
    // LAYERP: the layer settings before each change to them, newest last (LAYERPMODE on).
    std::vector<LayerpState> layerp_;
    bool layerp_mode_ = true;
    bool layerp_changed_ = false; ///< the last LAYERP / LAYERSTATE changed the layers
    /// The layers' settings (by name) and the current layer from `saved`; layers not in
    /// it, and names not found, are left. The current layer is never frozen.
    void restore_layer_settings(const std::vector<Layer>& saved, const std::string& current);
    void apply_layer_state(const LayerStateCommand& c);
    /// FIND and TCASE: every text-bearing object (the selection's, or all) whose text
    /// `edit` changes is re-created with the new text in group `group`; `edit` returns
    /// how many changes (matches) it made in one string. Returns the objects touched.
    std::size_t edit_texts(bool selection_only, std::uint64_t group, bool commit,
                           const std::function<int(std::string&, EntityKind)>& edit, std::size_t& changes);
    // PEDIT's vertex editor: the polyline, the current vertex (the X), the Break /
    // Straighten mark.
    void apply_pedit_vertex(const PeditCommand& c);
    /// ADDSELECTED: the current properties and layer before they were taken from an object.
    std::optional<std::pair<EntityProps, std::uint16_t>> props_saved_{};
    EntityHandle splinedit_{}; ///< SPLINEDIT's spline
    EntityHandle mleaderedit_{}; ///< MLEADEREDIT's multileader
    bool mleader_edit_changed_ = false; ///< the last MLEADEREDIT step changed it
    void apply_spline_edit(const SplineEditCommand& c);
    EntityHandle pv_handle_{};
    std::size_t pv_index_ = 0;
    std::optional<std::size_t> pv_mark_{};
    bool layer_tool_changed_ = false; ///< the last layer tool changed something (the drawing is modified)
    bool table_style_changed_ = false; ///< the last TableStyleCommand changed the table styles
    std::function<void(const ClipboardExport&)> clipboard_listener_;
    [[nodiscard]] EntityHandle most_recent_dimension() const;
    void apply_chain_dimension(const ChainDimensionCommand& c);
    // DIMCONTINUE / DIMBASELINE: the dimension selected to go on from (null = the last one
    // drawn), which of its extension lines (unset = the second for Continue, the first for
    // Baseline), and what each Add replaced, for Undo.
    EntityHandle chain_base_{};
    std::optional<bool> chain_from_a_{};
    std::vector<std::pair<EntityHandle, std::optional<bool>>> chain_stack_;
    void apply_dim_arrange(const DimArrangeCommand& c);
    void apply_dim_edit(const DimEditCommand& c);
    void apply_set_dim_override(const SetDimOverrideCommand& c);
    void apply_center_mark(const AddCenterMarkCommand& c);
    void apply_layer_edit(const LayerEditCommand& c);
    void apply_quick_dim(const QuickDimCommand& c);
    bool layer_edit_changed_ = false; ///< the last -LAYER option changed the layer table
    /// After the store removed layer `removed`: the undo and redo history, DIMLAYER and the
    /// layer tools' memories renumbered the way the store renumbered its objects (what was
    /// on the removed layer comes back on layer 0).
    void forget_layer(std::uint16_t removed);
    void reinstate_layer(std::uint16_t index); ///< the other way: a purged layer is back
    /// One PEDIT edit on `h`; the polyline it became (null when it could not be done,
    /// the reason reported unless `quiet`).
    EntityHandle pedit_one(EntityHandle h, const PeditCommand& c, bool quiet);
    void apply_reverse(const ReverseSelectionCommand& c);
    void apply_copy_to_layer(const CopyToLayerCommand& c);
    void apply_change_props(const ChangePropsCommand& c);
    void apply_overkill(const OverkillCommand& c);
    void apply_blend(const BlendCommand& c);
    void apply_boundary(const BoundaryCommand& c);
    void apply_ucs(const UcsCommand& c);
    std::map<std::uint64_t, std::vector<Ucs>> ucs_before_; ///< UCS Previous, for each drawing open
    void apply_centerline(const CenterlineCommand& c);
    /// The area round `p` as HATCH's pick point and BOUNDARY find it: the outer loop, then
    /// the islands inside it; nothing when no closed boundary encloses `p`.
    std::optional<std::vector<std::vector<Vec2>>> boundary_loops(Vec2 p);
    [[nodiscard]] static std::optional<std::vector<std::vector<Vec2>>> hatch_boundary_in(
        const GeometryStore& store, const std::vector<EntityHandle>& pool, Vec2 p, double gap_tolerance,
        double tess_tolerance = kDefaultTessTolerance, const SpatialGrid* grid = nullptr, BlockBoundaryCache* cache = nullptr);

public:
    /// The objects of the open space that a window (`crossing` false: wholly inside) or a
    /// crossing box (touching) with corners `a` and `b` selects: not those on layers that are
    /// off, frozen or locked, or hidden ones.
    [[nodiscard]] static std::vector<EntityHandle> select_in_box(const GeometryStore& store, Vec2 a, Vec2 b, bool crossing);
    /// Every live object of `store`, in every space.
    [[nodiscard]] static std::vector<EntityHandle> live_objects(const GeometryStore& store) { return all_live_in(store); }
    /// The outline HATCH finds around `p` among the objects of `store` that can be seen in its open space, and the closed polylines
    /// and circles inside it as islands: the outer loop first. Ends of open objects closer than
    /// `gap_tolerance` count as joined. Arcs and circles are chords at most `tess_tolerance` from the curve.
    /// Nothing when `p` is not inside a closed area.
    [[nodiscard]] static std::optional<std::vector<std::vector<Vec2>>> hatch_boundary(
        const GeometryStore& store, Vec2 p, double gap_tolerance = 0.0, double tess_tolerance = kDefaultTessTolerance);

private:
    /// The layer of that name, any case.
    [[nodiscard]] std::optional<std::uint16_t> layer_named(std::string_view name) const;
    /// A new line's properties: the current ones, on the current layer and space.
    [[nodiscard]] EntityProps fresh_props() const;
    /// A dimension re-created from `edited` in `group` in place of `h` (one change).
    EntityHandle replace_dimension(EntityHandle h, Command original, Command edited, std::uint64_t group);
    /// DIMLAYER: the layer new dimensions go on (unset = the current layer).
    std::optional<std::uint16_t> dim_layer_{};
    void apply_area_query(const AreaQueryCommand& c);
    [[nodiscard]] std::string list_geometry(EntityHandle h) const;
    [[nodiscard]] std::string list_block(EntityHandle h) const;
    void apply_measure_query(const MeasureQueryCommand& c);
    void apply_massprop();
    void apply_time(std::uint8_t op, int next_save_seconds);
    void apply_status(const std::string& modes);
    /// Fold the time this document has been active into its total editing time.
    void tick_edit_time();
    [[nodiscard]] DrawingTimes current_times() const;
    void apply_list_query(const ListQueryCommand& c);
    void apply_stretch(Vec2 delta, std::uint64_t group);
    /// CIRCLE Ttr / Tan, Tan, Tan: the objects under the picks, the tangent circle.
    void apply_circle_tangent(const AddCircleTangentCommand& c);
    /// FILLET / CHAMFER [Polyline]: every corner of the polyline under the pick.
    void apply_fillet_polyline(Vec2 pick, double radius, double pick_radius, std::uint64_t group);
    /// OFFSET with its options (the plain form calls this too).
    void apply_offset_cmd(const OffsetPickCommand& c);
    /// XLINE [Offset] and Ang [Reference]: the line under a pick gives the direction.
    void apply_xline_offset(const XlineOffsetCommand& c);
    void apply_xline_reference(const XlineReferenceCommand& c);
    /// The direction of the straight object (or polyline segment) under a pick.
    [[nodiscard]] bool straight_under_pick(Vec2 pick, double pick_radius, Vec2& a, Vec2& b) const;
    EntityHandle last_offset_ = EntityHandle::null(); ///< the newest offset, for [Multiple]
    /// OFFSET's side prompt: the object, the distance, and whether the band is up.
    OffsetPreviewCommand offset_preview_{};
    EntityHandle offset_preview_handle_ = EntityHandle::null();
    bool offset_preview_active_ = false;
    /// What offsetting `h` towards `side` makes: the distance (or the through point),
    /// the kernel's offset, and the source's properties on it.
    [[nodiscard]] bool offset_result(EntityHandle h, double distance, bool through, Vec2 side,
                                     int gap_type, bool to_current_layer, Command& out,
                                     std::string* why = nullptr) const;
    /// The polyline an edit is replacing (TRIM, BREAK, EXTEND, FILLET, CHAMFER): the
    /// pieces the edit builds from bare vertices take their widths, elevation and
    /// thickness from it. Set by inherit_polyline(), used by create_entity(), and
    /// forgotten when the next command starts.
    struct PolylineInherit {
        std::vector<Vec2> verts;
        std::vector<double> bulges;
        std::vector<double> widths;
        bool closed = false;
        double elevation = 0.0;
        double thickness = 0.0;
    };
    std::optional<PolylineInherit> poly_inherit_;
    void inherit_polyline(const Command& original);
    void apply_fillmode(bool on);
    void apply_justify_text(const JustifyTextCommand& c);
    /// A new attachment for a captured MTEXT, its box left where it is.
    void reattach_mtext(AddMTextCommand& m, std::uint8_t attach) const;
    /// match_properties, an MTEXT that takes the source's attachment staying in its box.
    int match_in_place(Command& target, const MatchPropFilter& filter) const;
    void apply_scale_text(const ScaleTextCommand& c);
    void apply_text_to_mtext(const TextToMTextCommand& c);
    /// An edit may touch it: valid, on a layer that is on, thawed and unlocked.
    [[nodiscard]] bool editable_entity(EntityHandle h) const { return store_.is_valid(h) && selectable(h); }
    bool mirrtext_ = false; ///< MIRRTEXT: 0 keeps mirrored text readable (the default)
    std::uint8_t dimassoc_ = 2; ///< DIMASSOC: 2, new dimensions are associative; 0 or 1, not
    bool hpassoc_ = true;       ///< HPASSOC: new hatches are associative
    /// An associative dimension with points on objects about to be edited (#59): which of
    /// its def points (a, b, line_pt) are on them and follow them.
    struct DimFollow {
        EntityHandle dim;
        std::array<bool, 3> on{};
    };
    /// An associative hatch with boundary points on them (#41): which of its loop vertices.
    struct HatchFollow {
        EntityHandle hatch;
        std::vector<bool> on;
    };
    struct Followers {
        std::vector<DimFollow> dims;
        std::vector<HatchFollow> hatches;
        [[nodiscard]] bool empty() const noexcept { return dims.empty() && hatches.empty(); }
    };
    /// The associative dimensions and hatches, not among `edited`, with points on `edited`.
    [[nodiscard]] Followers followers_on(const std::vector<EntityHandle>& edited) const;
    /// DXF (#59): the objects the associative dimensions' points are on, as AutoCAD's
    /// DIMASSOC objects name them.
    [[nodiscard]] std::vector<io::DocDimRef> dim_refs_for_dxf() const;
    /// DXF (#41): the objects each boundary loop of the associative hatches lies on.
    [[nodiscard]] std::vector<io::DocHatchRef> hatch_refs_for_dxf() const;
    /// Those not `skip`ped with points in [lo, hi] that `follows` says go along (hatches use
    /// `hatch_follows` when given: they are not associative with what is inside blocks).
    [[nodiscard]] Followers collect_followers(const std::function<bool(EntityHandle)>& skip, Vec2 lo, Vec2 hi,
                                              const std::function<bool(Vec2, std::uint8_t)>& follows,
                                              const std::function<bool(Vec2, std::uint8_t)>& hatch_follows = {}) const;
    /// After an edit that replaced objects (TRIM, EXTEND, LENGTHEN, BREAK, FILLET, CHAMFER) in
    /// undo group `group`: the associative dimensions and hatches on what it replaced go to
    /// what replaced it -- a point at a trimmed end to the new end.
    void follow_replaced(std::uint64_t group);
    /// Takes each one's following points through `map`; when all of them follow and `whole` is
    /// given, it is transformed as a whole instead (as if it had been selected).
    void move_followers(const Followers& follows, const std::function<Vec2(Vec2)>& map,
                        const std::function<void(Command&)>& whole, std::uint64_t group);
    void apply_dim_assoc(const DimAssocCommand& c);
    /// An array's copy: made, or with array_sink_ set, kept there (the preview).
    void emit_copy(const Command& copy, std::uint64_t group);
    void apply_array_preview(const ArrayPreviewCommand& c);
    std::vector<Command>* array_sink_ = nullptr;
    std::vector<Command> array_preview_; ///< ArrayPreviewCommand's copies, drawn as a preview
    void apply_dim_grip_menu(const DimGripMenuCommand& c);
    void apply_hatch_edit(const HatchEditCommand& c);
    void apply_replace_block(const ReplaceBlockCommand& c);
    void apply_attsync(const AttSyncCommand& c);
    void apply_draw_order(const DrawOrderCommand& c);
    /// The objects DRAWORDER moves Above or Under the reference objects (Op::Keep).
    std::vector<EntityHandle> draworder_moving_;
    /// MLEADERSTYLE Modify: the multileaders drawn with `style` drawn again as it now is (in
    /// `group`); how many.
    int restyle_mleaders(std::uint16_t style, std::uint64_t group);
    [[nodiscard]] bool mleader_style_in_use(std::uint16_t style) const;
    /// A block given a new definition, the references' attribute values carried by tag into
    /// it (ATTSYNC's job in AutoCAD, done as the definition changes).
    void redefine_block_by_tags(std::uint16_t index, const BlockDef& def);
    /// DIMASSOC 0: the dimensions the last command drew, exploded in its undo step.
    void explode_new_dimensions();
    EntityProps current_props_{}; ///< CECOLOR / CELTYPE / CELWEIGHT: fresh objects' overrides
    void apply_chamfer_polyline(Vec2 pick, double dist1, double dist2, double pick_radius,
                                std::uint64_t group, double angle = -1.0);
    /// One stretched entity: the handle it replaces and the edit that replaces it.
    struct StretchEdit {
        EntityHandle handle;
        Command edited;
    };
    /// THE stretch computation: every selected entity that would change under `delta`,
    /// with its edited form. Used by the commit AND by the live preview, so the rubber
    /// band cannot show something different from what the click will produce.
    [[nodiscard]] std::vector<StretchEdit> stretched_commands(Vec2 delta) const;
    void apply_copy_clipboard(std::optional<Vec2> base = std::nullopt);
    void apply_cut_clipboard(std::uint64_t group, std::optional<Vec2> base = std::nullopt);
    void apply_paste_clipboard(Vec2 at, std::uint64_t group, bool at_cursor);

    // --- modify (operate on the selection / a pick) ---
    void apply_move(Vec2 delta, bool copy, std::uint64_t group, bool say = false);
    void apply_mirror(Vec2 a, Vec2 b, bool erase_source, std::uint64_t group);
    void apply_offset(Vec2 pick, double radius, double distance, Vec2 side, std::uint64_t group);
    void apply_trim(Vec2 pick, double radius, std::uint64_t group);
    void apply_join(const std::vector<Vec2>& picks, double radius, std::uint64_t group, bool polyline);
    void apply_join_selection(double radius, std::uint64_t group, bool polyline, std::uint8_t jointype = 0);
    /// HATCH "Select objects" mode: build a hatch from the selected closed polylines.
    void apply_hatch_from_selection(const std::string& pattern, double scale, double angle,
                                    std::uint64_t group, Rgb color2 = {});
    /// HATCH "Pick internal point" mode: trace the boundary enclosing `p` (+ islands) from
    /// the surrounding geometry and create the hatch. Shared boundary builder below.
    void apply_hatch_pick_point(Vec2 p, const std::string& pattern, double scale, double angle,
                                std::uint64_t group, Rgb color2 = {});
    /// Shared JOIN core: merge every connected sub-chain among `ents` (lines/arcs/open
    /// polylines sharing endpoints within `radius`) into polyline(s), one undo group.
    /// `polyline`: PEDIT's Join -- a polyline of what touches, never JOIN's same-kind result.
    void join_entities(const std::vector<EntityHandle>& ents, double radius, std::uint64_t group,
                       bool polyline = false, std::uint8_t jointype = 0);
    /// JOIN's own kinds, before chaining into a polyline: lines along one line become one
    /// line, arcs on one circle one arc, elliptical arcs on one ellipse one elliptical arc
    /// (gaps allowed). False when the objects are not all one such kind.
    bool join_same_kind(const std::vector<EntityHandle>& ents, double tol, std::uint64_t group);
    void join_close(EntityHandle h, std::uint64_t group);
    void apply_rotate(Vec2 base, double angle, std::uint64_t group, bool copy = false);
    void apply_scale(Vec2 base, double factor, std::uint64_t group, bool copy = false);
    void apply_center_object(const CenterObjectCommand& c);
    /// What the centre mark or centre line `h` is of, where it is in the drawing.
    [[nodiscard]] std::optional<CenterObject> center_object_of(EntityHandle h) const;
    EntityHandle make_center_object(const CenterObject& c, const EntityProps& props, std::uint64_t group);
    EntityHandle remake_center_object(EntityHandle h, const CenterObject& c, std::uint64_t group);
    [[nodiscard]] double center_mark_size() const;
    /// After a command: the associative ones go with what it replaced. The undo list as the
    /// command found it says which changes are its own.
    void follow_center_objects(std::size_t groups, std::uint64_t group, std::size_t items);
    // Parametric constraints (constraint_engine.cpp). Objects go by EntityProps::field_id.
    void apply_add_constraint(const AddConstraintCommand& c);
    void apply_constraint_tool(const ConstraintToolCommand& c);
    void apply_set_parameter(const SetParameterCommand& c);
    bool take_parameters(ConstraintSet now, std::uint64_t group);
    /// After a command: the objects it changed bring those constrained to them along.
    void keep_constraints(std::size_t groups, std::uint64_t group, std::size_t items);
    void publish_constraints(RenderSnapshot& out) const;
    [[nodiscard]] std::map<std::uint16_t, EntityHandle> constrained_objects(const ConstraintSet& set) const;
    [[nodiscard]] ConstrainedShapes constrained_shapes(const std::map<std::uint16_t, EntityHandle>& objects) const;
    EntityHandle replace_object(EntityHandle h, const Command& with, std::uint64_t group);
    void change_constraints(ConstraintSet now, std::uint64_t group);
    /// Moves what hangs together with `seeds` the least way that satisfies `set`; the parts in
    /// `held` stay as far as they can. False, and nothing moved, when that cannot be.
    bool satisfy_constraints(const ConstraintSet& set, const std::set<std::uint16_t>& seeds,
                             const std::vector<ConstraintRef>& held, std::uint64_t group);
    /// The dimensions of the dimensional constraints put where what they measure is.
    void draw_constraint_dimensions(const ConstraintSet& set, std::uint64_t group);
    static void place_constraint_dimension(const Constraint& c, const ConstrainedShapes& shapes, AddDimensionCommand& d);
    void apply_region(const RegionCommand& c);
    /// The boundary of the region `h` is, where it is in the drawing.
    [[nodiscard]] std::optional<region::Loops> region_of(EntityHandle h) const;
    EntityHandle make_region(const region::Loops& loops, const EntityProps& props, std::uint64_t group);
    [[nodiscard]] std::string unique_block_name() const;
    /// "Line", "Wipeout", "Array (Polar)", "Region": what the user calls it.
    [[nodiscard]] std::string object_name(EntityHandle h) const;
    std::vector<EntityHandle> subtract_from_; ///< SUBTRACT's first selection
    /// The selection made one associative array object. False, with nothing changed, when some
    /// of it cannot be in a block: the array is separate copies then.
    bool make_array_object(BlockArray array, ParameterValues values, Vec2 from, double turn, std::uint64_t group);
    [[nodiscard]] std::optional<Vec2> selection_centre() const;
    bool apply_array_rect(const ArrayRectCommand& c);
    bool apply_array_path(const ArrayPathCommand& c);
    void apply_divide_measure(const DividePathCommand& c);
    void apply_break(const BreakCommand& c);
    void apply_align(const AlignSelectionCommand& c);
    void apply_lengthen(const LengthenCommand& c);
    bool nearest_boundary_ahead(EntityHandle self, Vec2 fix, Vec2 mov, Vec2& target) const;
    void apply_fillet_curves(EntityHandle h1, EntityHandle h2, Vec2 pick1, Vec2 pick2,
                             double radius, std::uint64_t group, bool trim);
    /// FILLET with an ellipse or a spline (and a line, arc, circle, ellipse or spline).
    void apply_fillet_free(EntityHandle h1, EntityHandle h2, Vec2 pick1, Vec2 pick2, double radius,
                           std::uint64_t group, bool trim);
    void apply_extend_arc(EntityHandle h, Vec2 pick, std::uint64_t group);
    void apply_purge(const PurgeCommand& c);
    /// What PURGE could remove right now, by name (nothing refers to them).
    void collect_purge_candidates(RenderSnapshot::PurgeCandidates& out) const;
    void apply_audit(bool fix, std::uint64_t command_group);
    void apply_define_block(const DefineBlockCommand& c);
    void apply_write_block(const WriteBlockCommand& c);
    void apply_pedit(const PeditCommand& c);
    [[nodiscard]] text::FieldContext field_context_now() const;
    /// The block-content form of `handles` (kinds a block can hold); `taken` lists the
    /// ones that went in, `skipped` counts the rest.
    void collect_block_content(const std::vector<EntityHandle>& handles, BlockContent& content,
                               std::vector<EntityHandle>& taken, int& skipped) const;
    void apply_refedit(const RefEditCommand& c);
    void apply_refset(const RefSetCommand& c);
    void apply_refclose(const RefCloseCommand& c);
    void apply_polyline_vertex(const PolylineVertexCommand& c);
    void apply_attach_image(const AttachImageCommand& c);
    void apply_image_clip(const SetImageClipCommand& c);
    void apply_layout(const LayoutCommand& c);
    void apply_create_viewport(const CreateViewportCommand& c);
    void apply_viewport_boundary(const ViewportBoundaryCommand& c);
    /// A viewport on the layout shown, with the whole model in it: a rectangle, or `points`.
    void create_viewport(Vec2 lo, Vec2 hi, const std::vector<Vec2>& points, const std::vector<double>& bulges,
                         std::uint64_t group);
    void apply_compare(const CompareCommand& c);
    void apply_xref_attach(const XrefAttachCommand& c);
    void apply_xref_reload(const XrefReloadCommand& c);
    void apply_xref_detach(const XrefDetachCommand& c);
    void apply_xref_bind(const XrefBindCommand& c);
    void apply_xref_path(const XrefPathCommand& c);
    void apply_xref_mode(const XrefModeCommand& c);
    void apply_xclip(const XclipCommand& c);
    void change_xrefs(const XrefChangeCommand& c, bool back); ///< does what the command did, or undoes it
    /// Does what a TableChangeCommand recorded, or takes it back.
    void change_tables(const TableChangeCommand& c, bool back);
    /// RENAME: true when the entry was renamed.
    bool rename_entry(RenameObjectCommand::Kind kind, const std::string& from, const std::string& to);
    /// Puts a change to the tables into the undo group `group` (0: no step).
    void push_table_change(std::uint64_t group, TableChangeCommand step);
    [[nodiscard]] std::string in_drawing_folder(const std::string& path) const; ///< a relative path, from the drawing's folder
    [[nodiscard]] std::string stored_path(const std::string& path) const; ///< relative when it is in the drawing's folder
    /// Re-read every XREF definition from its file (after a document is loaded).
    void reload_all_xrefs();
    /// Read `full_path` as block content named `name` into the block table (its own
    /// blocks as "name|block"); returns the index, or 0xFFFF with `err` set.
    /// `src_insunits` (if given) receives the referenced drawing's INSUNITS. `bind`
    /// (INSERT of a file): its own blocks come by their names, and the ones this
    /// drawing already has are kept as they are. The base point is its INSBASE.
    std::uint16_t load_xref_definition(const std::string& full_path, const std::string& name,
                                       const std::string& xref_path, std::string& err, std::uint8_t* src_insunits = nullptr,
                                       bool bind = false);
    void apply_load_block_file(const LoadBlockFileCommand& c);
    void apply_set_data_link(const SetDataLinkCommand& c);
    void apply_dim_break(const DimBreakCommand& c);
    bool opening_block_ = false; ///< REFEDIT explodes the reference: its objects keep their numbers
    bool open_refedit(EntityHandle h, std::uint64_t group); ///< REFEDIT on `h` (and BEDIT's reference)
    void apply_block_edit(const BlockEditCommand& c);
    // Dynamic blocks (block_editor.cpp).
    void apply_block_parameter(const BlockParameterCommand& c);
    void apply_dynamic_value(const DynamicValueCommand& c);
    /// The object's EntityProps::field_id, given to it when it has none (0: none is left).
    std::uint32_t object_id(EntityHandle h);
    void give_object_id(EntityHandle h, std::uint16_t id);
    /// The Block Editor's objects, those the visibility state hides among them.
    [[nodiscard]] std::vector<EntityHandle> edited_objects() const;
    void show_block_state(bool everything = false);
    [[nodiscard]] DynamicBlock edited_dynamic() const; ///< without the objects erased meanwhile
    [[nodiscard]] GeometryStore with_parameters_drawn() const;
    struct DynamicReference {
        std::uint16_t source = 0; ///< the dynamic block
        ParameterValues values;
    };
    [[nodiscard]] std::optional<DynamicReference> dynamic_reference(EntityHandle h) const;
    /// The dynamic reference whose parameter's grip is dragged, with the value it has there.
    [[nodiscard]] std::optional<DynamicReference> dragged_dynamic() const;
    /// The block that shows `source` with these values: itself, one there is, or a new one.
    std::uint16_t dynamic_instance(std::uint16_t source, ParameterValues values);
    void redraw_dynamic(std::uint16_t source, const DynamicBlock& before);
    void append_dynamic_fields(SelectionSummary& summary) const;
    /// Lengths, areas, angles and sizes of the selected objects, and their totals.
    void append_measurements(SelectionSummary& summary) const;
    bool set_dynamic_property(PropertyId id, const PropertyValue& value, std::uint64_t group);
    void apply_layer_merge(const LayerMergeCommand& c);
    void apply_hatch_extras(AddHatchCommand& cmd, const HatchExtras& x); ///< -HATCH's Origin, LAyer, COlor
    void apply_attout(const AttOutCommand& c);
    void apply_vpsync(const VpSyncCommand& c);
    void apply_extrim(const ExtrimCommand& c);
    void apply_attin(const AttInCommand& c);
    bool apply_insert_linked_table(const InsertLinkedTableCommand& c);
    bool apply_data_link_update(const DataLinkUpdateCommand& c);
    void apply_table_export(const TableExportCommand& c);
    void apply_mleader_edit(const MLeaderEditCommand& c);
    void apply_add_block_mleader(const AddBlockMLeaderCommand& c);
    void apply_collect_mleaders(const CollectMLeadersCommand& c);
    void apply_align_space(const AlignSpaceCommand& c);
    void apply_arc_text(const ArcTextCommand& c);
    void apply_super_hatch(const SuperHatchCommand& c);
    void apply_viewport_view(const SetViewportViewCommand& c);
    void apply_vplayer(const SetViewportLayerFreezeCommand& c);
    void apply_insert_attribs(const SetInsertAttribsCommand& c);
    void apply_block_attdefs(const SetBlockAttDefsCommand& c);
    /// The viewport under `pick` on the active layout (or the MSPACE layout), else the
    /// one whose frame is within `pick_radius`; null when none.
    [[nodiscard]] EntityHandle viewport_at(Vec2 pick, double pick_radius) const;
    [[nodiscard]] std::string fmt_len(double v) const;
    [[nodiscard]] std::string fmt_ang(double radians) const;
    [[nodiscard]] std::string fmt_included(double radians) const; ///< an angle between two directions
    void apply_revcloud_object(const RevcloudObjectCommand& c);
    void apply_revcloud_reverse(std::uint64_t group);
    /// With `ncopy`: NCOPY -- the selected reference left as it is, only the part nearest
    /// `ncopy->pick` added, moved by `ncopy->offset`.
    void apply_explode(std::uint64_t group, bool burst = false, const NestedCopyCommand* ncopy = nullptr);
    /// One and a half times the selection's width and height (either from the other when it
    /// has none): an array's default spacing.
    [[nodiscard]] Vec2 array_default_spacing() const;
    bool apply_array_polar(const ArrayPolarCommand& c);
    void apply_extend(Vec2 pick, double radius, std::uint64_t group);
    void apply_fillet(Vec2 pick1, Vec2 pick2, double radius, double pick_radius,
                      std::uint64_t group, bool trim = true);
    /// FILLET of a line with an open polyline's end segment, or of two open polylines' end
    /// segments: joined at their corner into one polyline, the corner rounded (AutoCAD's).
    void apply_fillet_join(EntityHandle h1, EntityHandle h2, Vec2 pick1, Vec2 pick2, double radius,
                           std::uint64_t group, bool trim);
    void apply_chamfer(Vec2 pick1, Vec2 pick2, double dist1, double dist2, double pick_radius,
                       std::uint64_t group, bool trim = true, double angle = -1.0);
    // Object-aware dimensioning: resolve the entity(ies) under the pick(s) via the
    // spatial index + selectable() gate and build the matching dimension from their
    // intrinsic geometry. The dimension captures DEF POINTS only (no entity ref), so
    // later deleting the source entity leaves it intact (no dangling reference).
    void apply_object_dimension(const AddObjectDimensionCommand& c);
    // Shared resolution: the entity(ies) under the pick(s) -> a dimension's def
    // points (a, b, line_pt). Used by both apply_object_dimension (create) and the
    // ResolveDimObjectCommand preview query, so there is one resolution path.
    [[nodiscard]] bool resolve_dim_defs(std::uint8_t type, Vec2 pick1, Vec2 pick2, double radius,
                          DimData& out, Vec2 pick3 = {}, Vec2 pick4 = {}) const;
    [[nodiscard]] std::optional<Command> annotative_as_styled(const Command& fresh, const EntityProps& props) const;
    [[nodiscard]] double annotation_factor_here() const; ///< the annotation scale's in model space, 1 on a layout
    void apply_annotation_scale(const SetAnnotationScaleCommand& c);
    // Property changes on the selection (erase+recreate so they're undoable).
    void apply_props_change(const std::function<void(EntityProps&)>& modify, std::uint64_t group);
    void apply_entity_layer(std::uint16_t layer, std::uint64_t group);
    void apply_entity_color(bool by_layer, Rgb color, std::uint64_t group);

    GeometryStore store_;
    NativeKernel2D kernel_;
    std::vector<std::uint8_t> layer_used_; ///< per layer: holds an entity (set on each geometry rebuild)
    HatchExtras hatch_extras_{};           ///< the hatch command in hand's Origin, LAyer and COlor
    BlockBoundaryCache block_boundary_; ///< the shapes of blocks as HATCH and BOUNDARY see them
    std::vector<EntityHandle> hatch_boundary_set_; ///< -HATCH Advanced > Boundary set > New
    /// The hatches HATCH's picked areas made, in turn (each pick's joins the one before). Undo
    /// brings an earlier one back under a new handle, which remap_history_handle writes in.
    std::vector<EntityHandle> pick_hatches_;
    /// The hatch the next picked area joins: the last of pick_hatches_ still in the drawing.
    [[nodiscard]] EntityHandle last_pick_hatch() const;
    /// MEASUREINIT: what a new drawing starts as -- MEASUREMENT, its unit (INSUNITS: inches or
    /// millimetres), and the Dashed, Center and Hidden of acad.lin (0) or acadiso.lin (1).
    /// Unset: Musa CAD's former definitions, unitless.
    std::optional<std::uint8_t> measureinit_;
    void apply_measureinit(std::uint8_t m);
    /// REVCLOUD Modify (RevcloudObjectCommand::modify).
    void apply_revcloud_modify(const RevcloudObjectCommand& c);
    void apply_mline_style(const MLineStyleCommand& c);
    void apply_mline_edit(const MLineEditCommand& c);
    /// The multiline nearest `p` within `radius` (null when there is none).
    [[nodiscard]] EntityHandle pick_mline(Vec2 p, double radius) const;
    std::uint8_t insunits_def_source_ = 4; ///< INSUNITSDEFSOURCE (millimetres)
    std::uint8_t insunits_def_target_ = 4; ///< INSUNITSDEFTARGET
    SpatialGrid grid_;
    MpscQueue<Command> queue_;
    TripleBuffer<RenderSnapshot> snapshots_;

    std::vector<Group> undo_;
    std::vector<Group> redo_;
    std::vector<EntityHandle> selection_;
    std::vector<EntityHandle> selection_before_apply_;         ///< see apply(): Previous
    std::vector<EntityHandle> previous_selection_;             ///< Select objects: Previous
    std::vector<std::vector<EntityHandle>> selection_history_; ///< Select objects: Undo
    std::vector<Command> oops_;                                ///< the last ERASE's objects
    bool pickstyle_hatch_ = false;                             ///< PICKSTYLE bit 2
    double current_celtscale_ = 1.0;                           ///< CELTSCALE
    double area_total_ = 0.0;                                  ///< AREA Add / Subtract
    std::chrono::steady_clock::time_point activated_at_ = std::chrono::steady_clock::now();
    bool timer_on_ = true;                                     ///< TIME's elapsed timer
    double timer_base_ = 0.0;                                  ///< seconds before the timer's start
    std::chrono::steady_clock::time_point timer_started_at_ = std::chrono::steady_clock::now();
    std::vector<Vec2> preview_lines_;                          ///< SELECTIONPREVIEW drag set
    std::vector<RenderSnapshot::PickCandidate> pick_candidates_;
    std::uint64_t pick_candidates_version_ = 0;
    RenderSnapshot::PurgeCandidates purge_cache_;
    bool purge_cache_valid_ = false;
    std::uint64_t purge_cache_serial_ = 0;
    // The Insert gallery's block pictures (RenderSnapshot::block_previews), and what they show.
    std::shared_ptr<const std::vector<std::vector<Vec2>>> block_previews_;
    std::uint64_t block_previews_serial_ = 0;
    std::uint64_t block_previews_doc_ = 0;
    std::uint8_t block_previews_units_ = 0; ///< the INSUNITS the previews were sized for
    // The style galleries' pictures (#78), and the styles they were drawn for.
    std::shared_ptr<const std::vector<std::vector<Vec2>>> dimstyle_previews_;
    std::shared_ptr<const std::vector<std::vector<Vec2>>> mleaderstyle_previews_;
    std::shared_ptr<const std::vector<std::vector<Vec2>>> tablestyle_previews_;
    std::vector<DimStyle> previewed_dimstyles_;
    std::vector<MLeaderStyle> previewed_mleaderstyles_;
    std::vector<TableStyle> previewed_tablestyles_;
    bool any_hidden_ = false;
    RefEditSession refedit_;

    // MATCHPROP source: the captured source entity (a snapshot of its property values as
    // an Add*Command) plus its handle, set by MatchPropPickSourceCommand and reused by
    // each MatchPropApplyCommand. Engine-side only; persists across a command's target
    // picks and is replaced on the next source pick. Does not affect the selection.
    std::optional<Command> match_source_;
    EntityHandle match_source_handle_;

    RenderSnapshot geom_cache_; // payload rebuilt only when geometry changes
    bool geom_dirty_ = true;
    bool pickstyle_group_ = true; ///< PICKSTYLE: pick a member -> select its group
    RenderSnapshot plot_snapshot_;          // fine-tolerance buffer for PLOT (geom-thread written)
    std::shared_ptr<const GeometryStore> plot_copy_; // what BuildPlotSnapshotCommand::copy took
    std::vector<EntityHandle> plot_selection_;       // ... and what was selected then, when asked
    std::atomic<std::uint64_t> plot_version_{0};
    std::uint64_t geom_version_ = 0; // bumps only when geometry changes

    // Honest command-result feedback, published in every snapshot. `report()`
    // records what an op actually did so the command line can echo the truth.
    void report(std::string message);
    std::string status_;
    std::uint64_t status_version_ = 0;

    // Persistence: unsaved-changes flag + a version that bumps on save/open/new.
    void load_document_replace(const Command& command); // Open / DXF import
    void new_document();
    bool dirty_ = false;
    std::uint64_t document_version_ = 0;
    bool lineweight_display_ = true; // LWDISPLAY (default on so default 0.25mm shows)

    Vec2 cursor_{};
    double pick_radius_ = 0.0;
    bool osnap_enabled_ = false;
    std::uint32_t snap_mask_ = kAllSnaps;
    Vec2 from_{};
    bool has_from_ = false;
    /// The ends the cursor has passed over since the last pick (Extension snap): newest
    /// last, at most seven, as AutoCAD keeps.
    std::vector<ExtensionPath> ext_paths_;

    // Zoom-adaptive tessellation: the view scale (world units / pixel) and the
    // half-octave bucket derived from it. Curves re-tessellate only when the bucket
    // changes (i.e. a meaningful zoom step), never on pan. `tess_tolerance_` is the
    // world-space chord tolerance fed to the kernel for the current bucket.
    double view_world_per_px_ = 1.0;
    int tess_bucket_ = 0;
    double tess_tolerance_ = kDefaultTessTolerance;

    // Pending object-dimension def points, published for the UI placement preview
    // (set by ResolveDimObjectCommand; never mutates the store or op-log).
    bool has_pending_dim_ = false;
    DimData pending_dim_{};
    std::uint64_t pending_dim_version_ = 0;

    // Active grip drag (direct manipulation). While armed, the dragged entity is
    // previewed on `grip_preview_store_` and published; the real store is untouched
    // until commit. Commit applies the edit as one undo group; cancel drops it.
    void apply_grip_commit(std::uint64_t group, bool copy = false);
    // Edit a text entity's content in place (TEXT/MTEXT/QLEADER label), preserving
    // all other fields, as one undo group. Used by double-click + TEXTEDIT.
    void apply_text_edit(Vec2 at, double pick_radius, const std::string& content,
                         std::uint64_t group, std::optional<std::uint8_t> attach = {});
    // PR palette: set one property on every selected entity as one undo group.
    void apply_set_property(PropertyId id, const PropertyValue& value, std::uint64_t group);
    // MATCHPROP: capture the entity nearest `point` as the source; apply the captured
    // source's filtered properties to the entity nearest `point` (one undo group each).
    void apply_match_pick_source(Vec2 point, double radius);
    void apply_match_source_from_selection(); // noun-verb: source = first selected entity
    void apply_match_apply(Vec2 point, double radius, const MatchPropFilter& filter,
                           std::uint64_t group);
    bool grip_active_ = false;
    EntityHandle grip_handle_{};
    std::uint32_t grip_index_ = 0;
    int grip_text_move_ = -1; ///< GripDragCommand::text_move of the drag under way
    int grip_variant_ = 0;    ///< GripDragCommand::variant of the drag under way
    Vec2 grip_origin_{};      ///< where the dragged grip was
    /// Another grip the drag moves by the same delta: a selected object's grip at the same
    /// point (they share it), or one made hot with Shift.
    struct GripPeer {
        EntityHandle handle;
        std::uint32_t index = 0;
        Vec2 origin{};
    };
    std::vector<GripPeer> grip_peers_;
    void begin_grip_drag(const GripDragCommand& c);
    /// The drag's edits: each object it changes, as it would be with the grips at the cursor.
    [[nodiscard]] std::vector<std::pair<EntityHandle, Command>> grip_edits() const;
    Vec2 grip_pos_{};
    GeometryStore grip_preview_store_;

    // STRETCH state. The crossing windows that built the current selection, kept so
    // STRETCH knows which vertices the user "caught" -- AutoCAD's rule is that a crossed
    // object stretches only those, while a picked or enclosed one moves whole. Valid only
    // while `stretch_windows_sel_` still equals `selection_`: any edit that replaces the
    // selection invalidates them without every such site having to know.
    std::vector<std::pair<Vec2, Vec2>> stretch_windows_;
    std::vector<std::vector<Vec2>> stretch_polygons_; ///< crossing polygons and lassos, the same
    std::vector<EntityHandle> stretch_windows_sel_;
    // The live rubber-band (StretchPreviewCommand): previewed on grip_preview_store_.
    bool stretch_preview_active_ = false;
    Vec2 stretch_preview_delta_{};
    // The live ROTATE / SCALE band (TransformPreviewCommand): the selection under the
    // transform, previewed on grip_preview_store_ like a grip drag. Ends with the commit.
    bool transform_preview_active_ = false;
    TransformPreviewCommand transform_preview_{};

    // Publish-cost bookkeeping. A publish runs on every cursor move, so anything in it
    // that scales with the scene or the selection is paid per mouse move -- which is
    // what makes a large drawing feel laggy. These make the per-move work O(1) in scene
    // size and O(selection) only when the selection or the drawing actually changed.
    std::uint64_t geom_cache_id_ = 0; ///< bumps on every scene rebuild; never resets
    std::uint64_t edit_serial_ = 0;   ///< bumps on every mutating command and rebuild
    // Selection highlight + property summary, rebuilt only when (selection, edit_serial)
    // changes; `sel_cache_build_` stamps the slots that already hold it.
    bool sel_cache_valid_ = false;
    std::uint64_t sel_cache_serial_ = 0;
    std::uint64_t sel_cache_build_ = 0;
    std::vector<EntityHandle> sel_cache_handles_;
    std::vector<Vec2> sel_cache_lines_;
    std::vector<Vec2> sel_cache_fills_;
    SelectionSummary sel_cache_summary_;
    // STRETCH's "was this object crossed by a recorded window" classification does not
    // depend on the drag delta, so it is computed once per (selection, windows, edit)
    // rather than on every preview frame. Mutable: stretched_commands() is const.
    mutable bool stretch_class_valid_ = false;
    mutable std::uint64_t stretch_class_serial_ = 0;
    mutable std::vector<EntityHandle> stretch_class_handles_;
    mutable std::vector<std::pair<Vec2, Vec2>> stretch_class_windows_;
    mutable std::vector<std::vector<Vec2>> stretch_class_polygons_;
    mutable std::vector<bool> stretch_class_crossed_;

    std::atomic<std::uint64_t> version_{0};
    threading::jthread worker_;
};

} // namespace musacad::core
