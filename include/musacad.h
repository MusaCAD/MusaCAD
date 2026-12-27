/* SPDX-License-Identifier: LGPL-3.0-or-later
 * Copyright (C) 2026 Pranay Kiran
 *
 * The Musa CAD library: read, make and change drawings from another program, in any language
 * that can call C. docs/C-API.md is the guide.
 *
 *   - Functions that return int give MC_OK (0), or an error code; mc_last_error() then says
 *     what went wrong, for the thread that called.
 *   - Text is UTF-8. A function that gives text takes a buffer and its size and returns the
 *     length the text has, without the final zero. Call it with NULL and 0 to ask how long.
 *   - A drawing belongs to whoever made or opened it, until mc_close(). One drawing is for one
 *     thread at a time; different drawings can be used on different threads.
 *   - Angles are in radians, counter-clockwise. Lengths are in the drawing's units.
 *   - An mc_entity stays the same until the object is deleted, or changed by a function that
 *     says it gives a new one. It means nothing in another drawing or after saving.
 */
#ifndef MUSACAD_H
#define MUSACAD_H

#include <stddef.h>
#include <stdint.h>

#if defined(MUSACAD_STATIC) /* built into the program itself */
#define MC_API
#elif defined(_WIN32)
#if defined(MUSACAD_LIBRARY_BUILD)
#define MC_API __declspec(dllexport)
#else
#define MC_API __declspec(dllimport)
#endif
#else
#define MC_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Goes up by 1 when functions are added. Within one major version of the library none is
 *  removed or changed. */
#define MC_API_VERSION 1

typedef struct mc_doc mc_doc;
typedef uint64_t mc_entity; /* 0: none */

enum mc_result {
    MC_OK = 0,
    MC_ERROR_ARGUMENT = 1, /* a NULL, a number that is not one, an unknown name */
    MC_ERROR_ENTITY = 2,   /* no such object, or not of the kind asked for */
    MC_ERROR_FILE = 3,     /* could not be read or written */
    MC_ERROR_GEOMETRY = 4, /* nothing to trim, pieces that do not meet, an offset too large */
    MC_ERROR_INTERNAL = 5
};

enum mc_type {
    MC_NONE = 0,
    MC_POINT = 1,
    MC_LINE = 2,
    MC_POLYLINE = 3,
    MC_CIRCLE = 4,
    MC_ARC = 5,
    MC_SPLINE = 6,
    MC_ELLIPSE = 7,
    MC_TEXT = 8,
    MC_MTEXT = 9,
    MC_DIMENSION = 10,
    MC_BLOCK_REFERENCE = 11,
    MC_HATCH = 12,
    MC_ATTRIBUTE_DEFINITION = 13,
    MC_OTHER = 100 /* leaders, tables, images, tolerances ... */
};

/** Colors: 0xRRGGBB, or one of these. */
#define MC_BY_LAYER (-1)
#define MC_BY_BLOCK (-2)

/* ---- The library ---------------------------------------------------------------------- */
MC_API int mc_api_version(void);
MC_API const char* mc_version(void); /* "0.12.0" */
MC_API const char* mc_last_error(void);

/* ---- Drawings -------------------------------------------------------------------------- */
MC_API mc_doc* mc_new(void);
/** A .musa or .dxf file; NULL when it cannot be read. */
MC_API mc_doc* mc_open(const char* path);
/** To a .musa or .dxf file, by the name's ending (DXF in the 2000 format). */
MC_API int mc_save(mc_doc* doc, const char* path);
/** DXF for "R12", "2000", "2004", "2007", "2010", "2013" or "2018". */
MC_API int mc_save_dxf(mc_doc* doc, const char* path, const char* version);
MC_API void mc_close(mc_doc* doc);
/** The `musacad --check` report: texts that overlap, leave the frame or use a missing glyph;
 *  with `lines`, those a line crosses too. As JSON. `problems` (or NULL) gets their number. */
MC_API size_t mc_check(mc_doc* doc, int lines, int* problems, char* buffer, size_t size);

/* ---- Making objects: 0 when it fails ---------------------------------------------------- */
/* They go on the current layer, in model space. */
MC_API mc_entity mc_add_point(mc_doc* doc, double x, double y);
MC_API mc_entity mc_add_line(mc_doc* doc, double x1, double y1, double x2, double y2);
MC_API mc_entity mc_add_circle(mc_doc* doc, double x, double y, double radius);
/** Counter-clockwise from `start` to `end`. */
MC_API mc_entity mc_add_arc(mc_doc* doc, double x, double y, double radius, double start, double end);
/** `xy` holds x and y of each point. `bulges` (or NULL) holds one number for each point: the
 *  tangent of a quarter of the angle the arc to the next point turns, 0 for a line. */
MC_API mc_entity mc_add_polyline(mc_doc* doc, const double* xy, const double* bulges, size_t points, int closed);
/** `major_x`, `major_y`: from the center to the end of the long axis. `ratio`: short to long.
 *  `start` and `end` are the angles 0 and 2 pi for a whole ellipse. */
MC_API mc_entity mc_add_ellipse(mc_doc* doc, double x, double y, double major_x, double major_y, double ratio,
                                double start, double end);
/** The same as a polyline of circular arcs, nowhere farther than `tolerance` from it. */
MC_API mc_entity mc_add_ellipse_arcs(mc_doc* doc, double x, double y, double major_x, double major_y, double ratio,
                                     double start, double end, double tolerance);
MC_API mc_entity mc_add_text(mc_doc* doc, double x, double y, double height, double angle, const char* text);
/** The distance along x or y between two points: along y when the dimension line's place is
 *  to the side of them. */
MC_API mc_entity mc_add_linear_dimension(mc_doc* doc, double x1, double y1, double x2, double y2, double line_x,
                                         double line_y);
/** The distance between two points, along the line through them. */
MC_API mc_entity mc_add_aligned_dimension(mc_doc* doc, double x1, double y1, double x2, double y2, double line_x,
                                          double line_y);

/* ---- Reading objects -------------------------------------------------------------------- */
/** The objects in the order they are drawn. */
MC_API size_t mc_count(mc_doc* doc);
MC_API mc_entity mc_entity_at(mc_doc* doc, size_t index);
MC_API int mc_type_of(mc_doc* doc, mc_entity entity);
MC_API int mc_get_point(mc_doc* doc, mc_entity entity, double xy[2]);
MC_API int mc_get_line(mc_doc* doc, mc_entity entity, double x1y1x2y2[4]);
MC_API int mc_get_circle(mc_doc* doc, mc_entity entity, double xyr[3]);
/** x, y, radius, start, end */
MC_API int mc_get_arc(mc_doc* doc, mc_entity entity, double arc[5]);
/** x, y, major x, major y, ratio, start, end */
MC_API int mc_get_ellipse(mc_doc* doc, mc_entity entity, double ellipse[7]);
/** How many points it has; 0 when it is no polyline. Fills up to `capacity` of them in `xy`
 *  (two numbers each) and `bulges`; each can be NULL. */
MC_API size_t mc_get_polyline(mc_doc* doc, mc_entity entity, double* xy, double* bulges, size_t capacity, int* closed);
/** x, y, height, angle of a text or multiline text. */
MC_API int mc_get_text_place(mc_doc* doc, mc_entity entity, double place[4]);
MC_API size_t mc_get_text(mc_doc* doc, mc_entity entity, char* buffer, size_t size);
/** What a dimension measures: a length, or for an angular one an angle. */
MC_API int mc_get_dimension(mc_doc* doc, mc_entity entity, double* measurement);
/** The smallest box round it: x1, y1, x2, y2. With the entity 0, round the whole drawing. */
MC_API int mc_get_bounds(mc_doc* doc, mc_entity entity, double box[4]);
/** 1 for a circle, a whole ellipse, a closed polyline or one whose ends meet; else 0. */
MC_API int mc_is_closed(mc_doc* doc, mc_entity entity);
/** Along a line, arc, circle, ellipse, polyline or spline; -1 for other objects. */
MC_API double mc_length(mc_doc* doc, mc_entity entity);

/* ---- Properties ------------------------------------------------------------------------- */
MC_API int mc_set_layer(mc_doc* doc, mc_entity entity, const char* layer);
MC_API size_t mc_get_layer(mc_doc* doc, mc_entity entity, char* buffer, size_t size);
MC_API int mc_set_color(mc_doc* doc, mc_entity entity, int32_t color);
MC_API int32_t mc_get_color(mc_doc* doc, mc_entity entity);
/** "ByLayer", "ByBlock", "Continuous", "Dashed", "Center", "Hidden", or one of the drawing's. */
MC_API int mc_set_linetype(mc_doc* doc, mc_entity entity, const char* linetype);
MC_API size_t mc_get_linetype(mc_doc* doc, mc_entity entity, char* buffer, size_t size);
/** Makes the group when there is none of this name. */
MC_API int mc_add_to_group(mc_doc* doc, const char* group, const mc_entity* entities, size_t count);

/* ---- Layers ----------------------------------------------------------------------------- */
MC_API size_t mc_layer_count(mc_doc* doc);
MC_API size_t mc_layer_name(mc_doc* doc, size_t index, char* buffer, size_t size);
/** MC_OK also when the layer is there already; it then gets this color. */
MC_API int mc_add_layer(mc_doc* doc, const char* name, int32_t color);
MC_API int mc_set_current_layer(mc_doc* doc, const char* name);

/* ---- Blocks ----------------------------------------------------------------------------- */
/** The objects leave the drawing and become the block, with its base point at x, y. */
MC_API int mc_define_block(mc_doc* doc, const char* name, double x, double y, const mc_entity* entities, size_t count);
MC_API size_t mc_block_count(mc_doc* doc);
MC_API size_t mc_block_name(mc_doc* doc, size_t index, char* buffer, size_t size);
MC_API mc_entity mc_add_block_reference(mc_doc* doc, const char* name, double x, double y, double scale_x,
                                        double scale_y, double angle);
/** x, y, scale x, scale y, angle; the block's name is mc_get_text(). */
MC_API int mc_get_block_reference(mc_doc* doc, mc_entity entity, double place[5]);
/** To be made part of a block: each reference has its own value. */
MC_API mc_entity mc_add_attribute_definition(mc_doc* doc, double x, double y, double height, const char* tag,
                                             const char* prompt, const char* value);
MC_API int mc_set_attribute(mc_doc* doc, mc_entity reference, const char* tag, const char* value);
MC_API size_t mc_get_attribute(mc_doc* doc, mc_entity reference, const char* tag, char* buffer, size_t size);

/* ---- Changing objects ------------------------------------------------------------------- */
MC_API int mc_delete(mc_doc* doc, mc_entity entity);
/** A copy moved by dx, dy; 0 when it fails. */
MC_API mc_entity mc_copy(mc_doc* doc, mc_entity entity, double dx, double dy);
/** These three give a new entity in place of the old one, or 0 with the old one unchanged. */
MC_API mc_entity mc_move(mc_doc* doc, mc_entity entity, double dx, double dy);
MC_API mc_entity mc_rotate(mc_doc* doc, mc_entity entity, double x, double y, double angle);
MC_API mc_entity mc_scale(mc_doc* doc, mc_entity entity, double x, double y, double factor);
/** The other way round: a line, or a polyline. Gives the new entity. */
MC_API mc_entity mc_reverse(mc_doc* doc, mc_entity entity);
/** Another path `distance` away: to the left of the way it runs, to the right when negative.
 *  Left of a circle, an arc or a counter-clockwise loop is inside. */
MC_API mc_entity mc_offset(mc_doc* doc, mc_entity entity, double distance);
/** One polyline of lines, arcs and open polylines whose ends meet, in any order; closed when
 *  its two ends meet. They leave the drawing. 0, with nothing changed, when they do not meet. */
MC_API mc_entity mc_join(mc_doc* doc, const mc_entity* entities, size_t count);
/** Cuts away the part of a line, arc, circle or polyline that x, y is nearest to, between the
 *  `edges` that cross it (lines, arcs, circles and polylines). The object is replaced by what
 *  is left: up to two, in `left` (an array of 2, or NULL). MC_ERROR_GEOMETRY, with nothing
 *  changed, when no edge crosses it. */
MC_API int mc_trim(mc_doc* doc, mc_entity entity, double x, double y, const mc_entity* edges, size_t count,
                   mc_entity* left);

#ifdef __cplusplus
}
#endif

#endif /* MUSACAD_H */
