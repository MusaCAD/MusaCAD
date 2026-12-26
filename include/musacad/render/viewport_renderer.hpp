// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "musacad/core/grid_settings.hpp"
#include "musacad/render/gpu/texture.hpp"
#include "musacad/core/image_decoder.hpp"
#include "musacad/core/render_snapshot.hpp"
#include "musacad/render/camera.hpp"
#include "musacad/render/overlay.hpp"
#include "musacad/render/gpu/buffer.hpp"
#include "musacad/render/gpu/command_buffer.hpp"
#include "musacad/render/gpu/device.hpp"
#include "musacad/render/gpu/pipeline.hpp"
#include "musacad/render/gpu/swapchain.hpp"

namespace musacad::render {

/// Per-frame rendering metrics. `scene_uploaded_bytes` is the bytes pushed to
/// GPU for scene geometry this frame -- it is 0 on camera-only frames, which is
/// how constraint B (zoom/pan independent of edit load) is measured.
struct RenderStats {
    std::uint32_t draw_calls = 0;
    std::size_t line_instances = 0;
    std::size_t point_instances = 0;
    std::size_t grid_lines = 0;
    std::size_t scene_uploaded_bytes = 0;
    std::size_t grid_uploaded_bytes = 0;
    std::uint64_t uploaded_version = 0;
};

/// Draws a RenderSnapshot through a backend-agnostic GpuDevice. Takes a snapshot
/// and a camera ONLY -- it never sees the GeometryStore or the geometry thread.
/// Scene instance buffers are re-uploaded only when the snapshot version
/// changes; pan/zoom merely updates a uniform, so camera motion costs no
/// re-upload.
class ViewportRenderer {
public:
    explicit ViewportRenderer(GpuDevice& device);

    void render(GpuRenderTarget& target, const core::RenderSnapshot& snapshot,
                const Camera2D& camera);

    /// One tile of a VPORTS layout: a framebuffer rectangle (origin bottom-left) and the
    /// camera whose viewport is that size. Only the active tile draws the crosshair, the
    /// command surface and the dynamic-input labels.
    struct TileView {
        int x = 0;
        int y = 0;
        int w = 1;
        int h = 1;
        Camera2D camera;
        bool active = false;
    };
    /// Renders every tile (each clipped to its rectangle) and the borders between them,
    /// the active one outlined in the grip blue.
    void render_tiles(GpuRenderTarget& target, const core::RenderSnapshot& snapshot,
                      const std::vector<TileView>& tiles);

    /// Overlay text (e.g. "FPS 144") drawn in screen space; set per frame.
    void set_overlay_text(std::string text) { overlay_text_ = std::move(text); }
    /// The raster decoder used on a texture-cache miss (the UI's QtImageDecoder; may be
    /// null, in which case images draw as their frame only).
    void set_image_decoder(const core::IImageDecoder* decoder) noexcept { image_decoder_ = decoder; }

    /// Crosshair state (render-side; from the raw cursor, every frame).
    void set_cursor(bool visible, float screen_x, float screen_y) {
        cursor_visible_ = visible;
        cursor_x_ = screen_x;
        cursor_y_ = screen_y;
    }
    void set_grid_visible(bool visible) { grid_visible_ = visible; }
    /// GRID's spacing, major lines, adaptive behaviour and limits (see build_grid).
    void set_grid_settings(const core::GridSettings& g) { grid_settings_ = g; }

    /// Device pixel density for AutoCAD-accurate lineweight display, in *logical*
    /// pixels per millimetre = screen DPI / 25.4. The framebuffer is in PHYSICAL
    /// device pixels, so the effective px/mm used for rendering is this times the
    /// device-pixel-ratio (see set_device_pixel_ratio) -- that is the HiDPI fix:
    /// a 0.25 mm line is the same physical thickness on a 1x monitor and a 2x
    /// laptop. Defaults to a 96-DPI assumption (~3.78 px/mm) for offscreen/test use.
    void set_device_pixels_per_mm(float px_per_mm) {
        if (px_per_mm > 0.0f) {
            device_px_per_mm_ = px_per_mm;
        }
    }

    /// Device-pixel-ratio of the target surface (Qt devicePixelRatio). The
    /// framebuffer is DPR x denser than logical pixels, so lineweights AND all
    /// screen-space markers (grips, snap glyph, crosshair/pick-box) are scaled by
    /// it to a consistent physical size across displays. Default 1 (offscreen/test).
    void set_device_pixel_ratio(float dpr) {
        if (dpr > 0.0f) {
            device_pixel_ratio_ = dpr;
        }
    }

    /// UCSICON: 0 not drawn; bit 1 drawn; bit 2 at the origin when it is on screen, in the
    /// lower-left corner otherwise. `paper`: the paper-space triangle. Off until set, so the
    /// renderer's own tests and harnesses draw only what they ask for.
    void set_ucs(const core::Ucs& u) { ucs_ = u; }
    void set_ucs_icon(int mode, bool paper) {
        ucs_icon_ = mode;
        ucs_paper_ = paper;
    }

    /// TRANSPARENCYDISPLAY / TPY: layer transparency drawn (on) or every batch opaque.
    void set_transparency_display(bool on) { transparency_display_ = on; }

    /// The grips (GRIPS, GRIPSIZE, GRIPCOLOR, GRIPHOT, GRIPHOVER): their half size in logical
    /// pixels (0: not drawn) and their colours, packed 0xRRGGBB (0: the theme's) -- a grip
    /// grabbed in the hot colour, one under the cursor in the hover colour.
    void set_grip_style(double half_px, std::uint32_t normal_rgb, std::uint32_t hot_rgb, std::uint32_t hover_rgb = 0) {
        grip_half_px_ = half_px;
        grip_rgb_ = normal_rgb;
        hot_grip_rgb_ = hot_rgb;
        hover_grip_rgb_ = hover_rgb;
    }

    /// Transient interaction overlay (preview, selection rect, ghost), composed
    /// on the UI thread and handed in each frame.
    /// The overlay is shared, immutable, and referenced -- not copied -- per frame.
    void set_overlay(std::shared_ptr<const RenderOverlay> overlay) {
        overlay_ptr_ = std::move(overlay);
    }

    [[nodiscard]] const RenderStats& stats() const noexcept { return stats_; }

private:
    void upload_scene(const core::RenderSnapshot& snapshot);
    /// The scene (sheet, grid, geometry, selection) into the current viewport of `vw` x
    /// `vh` pixels through `camera`; the cursor-bound surfaces only when `overlays`.
    void render_view(const core::RenderSnapshot& snapshot, const Camera2D& camera, int vw, int vh,
                     bool overlays);
    void draw_ucs_icon(GpuCommandBuffer& cmd, int width, int height, const Camera2D& camera);
    void draw_tile_borders(GpuCommandBuffer& cmd, int width, int height,
                           const std::vector<TileView>& tiles);
    void draw_overlay(GpuCommandBuffer& cmd, int width, int height);
    /// On-canvas Dynamic Input value fields: a boxed number at each label's
    /// world anchor (projected with the scene camera, so always glued to geometry).
    void draw_dyn_labels(GpuCommandBuffer& cmd, int width, int height, const Camera2D& camera);
    /// On-canvas command-input surface (entry box + autocomplete + sub-prompts). The
    /// primitives are pre-laid-out screen-space by the UI thread; this just batches them.
    void draw_canvas_command(GpuCommandBuffer& cmd, int width, int height);
    void draw_canvas_ui(GpuCommandBuffer& cmd, int width, int height, const CanvasCommandUI& ui);
    void draw_crosshair_and_snap(GpuCommandBuffer& cmd, int width, int height,
                                 const core::RenderSnapshot& snapshot, const Camera2D& camera);
    void draw_construction_lines(GpuCommandBuffer& cmd, const core::RenderSnapshot& snapshot,
                                 const Camera2D& camera);
    void draw_selection_and_interaction(GpuCommandBuffer& cmd, const core::RenderSnapshot& snapshot,
                                        const core::Mat3& view);

    GpuDevice& device_;
    std::unique_ptr<GpuPipeline> line_pipeline_;
    std::unique_ptr<GpuPipeline> point_pipeline_;
    std::unique_ptr<GpuPipeline> thick_pipeline_; // scene lines (screen-space width)
    std::unique_ptr<GpuPipeline> fill_pipeline_;  // filled triangles (overlays: the sheet, highlights)
    std::unique_ptr<GpuPipeline> scene_fill_pipeline_; // the scene's fills, with their draw order (depth)
    std::unique_ptr<GpuPipeline> canvas_text_pipeline_;
    std::unique_ptr<GpuPipeline> image_pipeline_; // textured quads (IMAGE entities)
    std::unique_ptr<GpuBuffer> image_buffer_;     // the image quads' vertices (stream)
    std::unique_ptr<GpuBuffer> line_instances_;
    std::unique_ptr<GpuBuffer> point_instances_;
    std::unique_ptr<GpuBuffer> fill_buffer_;
    std::unique_ptr<GpuBuffer> wipeout_buffer_; ///< WIPEOUT mask triangles (background colour)
    std::unique_ptr<GpuBuffer> grid_minor_;
    std::unique_ptr<GpuBuffer> grid_major_;
    std::unique_ptr<GpuBuffer> overlay_buffer_;
    std::unique_ptr<GpuBuffer> aux_buffer_;
    std::unique_ptr<GpuCommandBuffer> cmd_;

    std::vector<float> scratch_;
    std::string overlay_text_;

    bool cursor_visible_ = false;
    float cursor_x_ = 0.0f;
    float cursor_y_ = 0.0f;
    bool grid_visible_ = true;
    core::GridSettings grid_settings_{};
    float device_px_per_mm_ = 96.0f / 25.4f; // ~3.78 px/mm @ 96 DPI (AutoCAD default)
    float device_pixel_ratio_ = 1.0f;        // Qt devicePixelRatio (HiDPI scaling)
    double grip_half_px_ = 5.0;              // GRIPSIZE; 0 = GRIPS off
    bool transparency_display_ = true;       // TRANSPARENCYDISPLAY
    core::Ucs ucs_{};                        // the axes of the grid, the crosshairs and the icon
    int ucs_icon_ = 0;                       // UCSICON (bits: 1 on, 2 at the origin)
    bool ucs_paper_ = false;
    [[nodiscard]] float batch_alpha(const core::ColorBatch& b) const noexcept {
        return transparency_display_ ? static_cast<float>(b.alpha) / 255.0f : 1.0f;
    }
    std::uint32_t grip_rgb_ = 0;             // GRIPCOLOR as 0xRRGGBB, 0 = the theme's
    std::uint32_t hot_grip_rgb_ = 0;         // GRIPHOT
    std::uint32_t hover_grip_rgb_ = 0;       // GRIPHOVER
    std::shared_ptr<const RenderOverlay> overlay_ptr_;
    [[nodiscard]] const RenderOverlay& overlay() const {
        static const RenderOverlay kEmpty{};
        return overlay_ptr_ ? *overlay_ptr_ : kEmpty;
    }

    std::uint64_t uploaded_version_ = ~0ull;
    std::uint64_t uploaded_geometry_id_ = ~0ull;
    std::size_t line_count_ = 0;  ///< scene line instances currently on GPU
    std::size_t point_count_ = 0; ///< scene point instances currently on GPU
    std::size_t fill_count_ = 0;  ///< scene fill vertices currently on GPU
    std::size_t wipeout_count_ = 0; ///< WIPEOUT mask vertices currently on GPU
    // Texture cache for IMAGE entities, keyed by definition index; a definition's
    // version change (re-pointed or re-embedded) re-decodes. Decoding happens here, on
    // the render thread, on a miss only.
    struct CachedTexture {
        std::uint32_t version = 0;
        std::unique_ptr<GpuTexture> texture; ///< null when the image could not be decoded
    };
    std::unordered_map<std::uint16_t, CachedTexture> textures_;
    const core::IImageDecoder* image_decoder_ = nullptr;
    void draw_images(GpuCommandBuffer& cmd, const core::RenderSnapshot& snapshot,
                     const core::Mat3& view);
    // Per-colour(+weight) batches over the uploaded scene buffers (cached at upload
    // time; one small draw per batch resolves per-entity colour/lineweight).
    std::vector<core::ColorBatch> line_batches_;
    std::vector<core::ColorBatch> point_batches_;
    std::vector<core::ColorBatch> fill_batches_;

    RenderStats stats_;
};

} // namespace musacad::render
