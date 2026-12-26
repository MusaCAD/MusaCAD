/* SPDX-License-Identifier: LGPL-3.0-or-later
 * Copyright (C) 2026 Pranay Kiran
 *
 * The C API used from C, and only through musacad.h. Give it a folder it can write in.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "musacad.h"

static int failures = 0;
static int checks = 0;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(x)) {                                                                                \
            ++failures;                                                                            \
            printf("%s:%d: %s  [%s]\n", __FILE__, __LINE__, #x, mc_last_error());                   \
        }                                                                                          \
    } while (0)
#define NEAR(a, b) (fabs((a) - (b)) < 1e-9)

static const double pi = 3.14159265358979323846;

static const char* text_of(size_t (*f)(mc_doc*, mc_entity, char*, size_t), mc_doc* d, mc_entity e) {
    static char buffer[256];
    buffer[0] = '\0';
    f(d, e, buffer, sizeof buffer);
    return buffer;
}

static void objects(void) {
    mc_doc* d = mc_new();
    double v[7];
    mc_entity line = mc_add_line(d, 0, 0, 30, 40);
    mc_entity circle = mc_add_circle(d, 10, 20, 5);
    mc_entity arc = mc_add_arc(d, 0, 0, 10, 0, pi / 2);
    mc_entity point = mc_add_point(d, 1, 2);
    mc_entity ellipse = mc_add_ellipse(d, 0, 0, 10, 0, 0.5, 0, 2 * pi);
    mc_entity text = mc_add_text(d, 5, 6, 2.5, 0, "Bohrung \xC3\x98" "10");
    CHECK(line && circle && arc && point && ellipse && text);
    CHECK(mc_count(d) == 6);
    CHECK(mc_entity_at(d, 0) == line && mc_entity_at(d, 5) == text);
    CHECK(mc_entity_at(d, 6) == 0);
    CHECK(mc_type_of(d, line) == MC_LINE && mc_type_of(d, ellipse) == MC_ELLIPSE && mc_type_of(d, text) == MC_TEXT);
    CHECK(mc_get_line(d, line, v) == MC_OK && v[2] == 30 && v[3] == 40);
    CHECK(mc_get_circle(d, circle, v) == MC_OK && v[0] == 10 && v[1] == 20 && v[2] == 5);
    CHECK(mc_get_arc(d, arc, v) == MC_OK && v[2] == 10 && NEAR(v[4], pi / 2));
    CHECK(mc_get_point(d, point, v) == MC_OK && v[1] == 2);
    CHECK(mc_get_ellipse(d, ellipse, v) == MC_OK && v[2] == 10 && v[4] == 0.5);
    CHECK(mc_get_text_place(d, text, v) == MC_OK && v[0] == 5 && v[2] == 2.5);
    CHECK(strcmp(text_of(mc_get_text, d, text), "Bohrung \xC3\x98" "10") == 0);
    CHECK(NEAR(mc_length(d, line), 50) && NEAR(mc_length(d, circle), 10 * pi) && NEAR(mc_length(d, arc), 5 * pi));
    CHECK(mc_length(d, text) == -1);
    CHECK(mc_is_closed(d, circle) == 1 && mc_is_closed(d, ellipse) == 1 && mc_is_closed(d, line) == 0);
    CHECK(mc_get_bounds(d, circle, v) == MC_OK && fabs(v[0] - 5) < 1e-6 && fabs(v[3] - 25) < 1e-6);

    /* A buffer too small never cuts a character in two. */
    {
        char small[10];
        CHECK(mc_get_text(d, text, small, sizeof small) == 12);
        CHECK(strcmp(small, "Bohrung ") == 0);
        CHECK(mc_get_text(d, text, NULL, 0) == 12);
    }

    /* The wrong kind, a deleted object, no drawing, and numbers that are none. */
    CHECK(mc_get_circle(d, line, v) == MC_ERROR_ENTITY && strlen(mc_last_error()) > 0);
    CHECK(mc_delete(d, circle) == MC_OK && mc_get_circle(d, circle, v) == MC_ERROR_ENTITY && mc_count(d) == 5);
    CHECK(mc_add_circle(d, 3, 3, 3) != circle);
    CHECK(mc_get_circle(d, circle, v) == MC_ERROR_ENTITY);
    CHECK(mc_get_line(NULL, line, v) == MC_ERROR_ARGUMENT);
    CHECK(mc_get_line(d, 0, v) == MC_ERROR_ENTITY && mc_get_line(d, (mc_entity)-1, v) == MC_ERROR_ENTITY);
    CHECK(mc_get_line(d, line, NULL) == MC_ERROR_ARGUMENT);
    CHECK(mc_add_line(d, NAN, 0, 1, 1) == 0 && mc_add_circle(d, 0, 0, INFINITY) == 0);
    CHECK(mc_add_circle(d, 0, 0, -1) == 0 && mc_add_line(d, 1, 1, 1, 1) == 0 && mc_add_line(NULL, 0, 0, 1, 1) == 0);
    CHECK(mc_count(NULL) == 0);
    mc_close(d);
    mc_close(NULL);
}

static void polylines(void) {
    mc_doc* d = mc_new();
    const double slot[] = {0, 0, 40, 0, 40, 10, 0, 10};
    const double bulges[] = {0, 1, 0, 1};
    double xy[8];
    double b[4];
    double v[4];
    int closed = 0;
    size_t i = 0;
    mc_entity e = mc_add_polyline(d, slot, bulges, 4, 1);
    CHECK(mc_get_polyline(d, e, NULL, NULL, 0, NULL) == 4);
    CHECK(mc_get_polyline(d, e, xy, b, 4, &closed) == 4 && closed == 1);
    for (i = 0; i < 8; ++i) {
        CHECK(xy[i] == slot[i]);
    }
    CHECK(b[1] == 1 && b[2] == 0);
    CHECK(NEAR(mc_length(d, e), 80 + 10 * pi));

    /* Outside a counter-clockwise loop is to its right. */
    {
        mc_entity out = mc_offset(d, e, -3);
        CHECK(out != 0 && fabs(mc_length(d, out) - (80 + 16 * pi)) < 1e-6);
        CHECK(mc_get_bounds(d, out, v) == MC_OK && fabs(v[0] + 8) < 1e-6 && fabs(v[1] + 3) < 1e-6);
        CHECK(mc_offset(d, e, 6) == 0);
    }
    /* The other way round. */
    {
        const double open[] = {0, 0, 10, 0, 10, 10};
        const double one[] = {0, 0.5, 0};
        mc_entity p = mc_reverse(d, mc_add_polyline(d, open, one, 3, 0));
        CHECK(mc_get_polyline(d, p, xy, b, 4, &closed) == 3 && closed == 0);
        CHECK(xy[0] == 10 && xy[1] == 10 && xy[4] == 0 && b[0] == -0.5 && b[1] == 0);
    }
    /* An ellipse as arcs, near enough and closed. */
    {
        mc_entity arcs = mc_add_ellipse_arcs(d, 0, 0, 50, 0, 0.4, 0, 2 * pi, 0.001);
        mc_entity exact = mc_add_ellipse(d, 0, 0, 50, 0, 0.4, 0, 2 * pi);
        CHECK(arcs != 0 && mc_type_of(d, arcs) == MC_POLYLINE && mc_is_closed(d, arcs));
        CHECK(fabs(mc_length(d, arcs) - mc_length(d, exact)) < 0.01);
        CHECK(mc_get_polyline(d, arcs, NULL, NULL, 0, NULL) < 100);
    }
    mc_close(d);
}

static void joining_and_trimming(void) {
    mc_doc* d = mc_new();
    mc_entity parts[4];
    mc_entity left[2] = {0, 0};
    mc_entity joined;
    mc_entity edge;
    mc_entity line;
    mc_entity circle;
    double v[5];
    parts[0] = mc_add_line(d, 0, 0, 40, 0);
    parts[1] = mc_add_line(d, 0, 10, 40, 10); /* the wrong way round */
    parts[2] = mc_add_arc(d, 40, 5, 5, -pi / 2, pi / 2);
    parts[3] = mc_add_arc(d, 0, 5, 5, pi / 2, 3 * pi / 2);
    joined = mc_join(d, parts, 4);
    CHECK(joined != 0 && mc_count(d) == 1 && mc_is_closed(d, joined));
    CHECK(NEAR(mc_length(d, joined), 80 + 10 * pi));

    line = mc_add_line(d, 100, 0, 200, 0);
    edge = mc_add_line(d, 150, -10, 150, 10);
    parts[0] = line;
    parts[1] = edge;
    CHECK(mc_join(d, parts, 2) == 0 && mc_count(d) == 3);
    CHECK(mc_trim(d, line, 190, 0, &edge, 1, left) == MC_OK && left[0] != 0 && left[1] == 0);
    CHECK(mc_get_line(d, left[0], v) == MC_OK && v[0] == 100 && v[2] == 150);
    CHECK(mc_trim(d, left[0], 120, 0, &joined, 1, left) == MC_ERROR_GEOMETRY);

    circle = mc_add_circle(d, 150, 0, 5);
    CHECK(mc_trim(d, circle, 145, 0, &edge, 1, left) == MC_OK && left[0] != 0 && left[1] == 0);
    CHECK(mc_type_of(d, left[0]) == MC_ARC && mc_get_arc(d, left[0], v) == MC_OK && fabs(v[2] - 5) < 1e-9);
    CHECK(NEAR(mc_length(d, left[0]), 5 * pi));
    CHECK(mc_get_bounds(d, left[0], v) == MC_OK && fabs(v[2] - 155) < 1e-6);
    mc_close(d);
}

static void changing(void) {
    mc_doc* d = mc_new();
    double v[5];
    mc_entity a = mc_add_line(d, 0, 0, 10, 0);
    mc_entity b = mc_copy(d, a, 0, 5);
    mc_entity c;
    CHECK(b != 0 && b != a && mc_count(d) == 2);
    c = mc_rotate(d, a, 0, 0, pi / 2);
    CHECK(c != 0 && mc_get_line(d, c, v) == MC_OK && NEAR(v[2], 0) && NEAR(v[3], 10));
    CHECK(mc_get_line(d, a, v) == MC_ERROR_ENTITY);
    c = mc_scale(d, b, 0, 0, 2);
    CHECK(c != 0 && mc_get_line(d, c, v) == MC_OK && v[1] == 10 && v[2] == 20);
    c = mc_move(d, c, 1, 1);
    CHECK(c != 0 && mc_get_line(d, c, v) == MC_OK && v[0] == 1 && v[1] == 11);
    CHECK(mc_count(d) == 2);
    mc_close(d);
}

static void properties_and_files(const char* folder) {
    static const char* const formats[] = {"part.musa", "part.dxf", "part-r12.dxf", "part-2018.dxf"};
    mc_doc* d = mc_new();
    char path[1024];
    char name[64];
    size_t i = 0;
    mc_entity cut;
    mc_entity dim;
    double m = 0;
    CHECK(mc_add_layer(d, "CUT", 0xFF0000) == MC_OK && mc_add_layer(d, "A|B", 0) == MC_ERROR_ARGUMENT);
    CHECK(mc_set_current_layer(d, "cut") == MC_OK && mc_set_current_layer(d, "missing") == MC_ERROR_ARGUMENT);
    cut = mc_add_line(d, 0, 0, 100, 0);
    CHECK(strcmp(text_of(mc_get_layer, d, cut), "CUT") == 0 && mc_get_color(d, cut) == MC_BY_LAYER);
    CHECK(mc_set_color(d, cut, 0x00FF00) == MC_OK && mc_get_color(d, cut) == 0x00FF00);
    CHECK(mc_set_linetype(d, cut, "Center") == MC_OK && strcmp(text_of(mc_get_linetype, d, cut), "Center") == 0);
    CHECK(mc_set_linetype(d, cut, "NoSuch") == MC_ERROR_ARGUMENT);
    CHECK(mc_set_layer(d, cut, "0") == MC_OK && strcmp(text_of(mc_get_layer, d, cut), "0") == 0);
    CHECK(mc_set_layer(d, cut, "CUT") == MC_OK);
    CHECK(mc_add_to_group(d, "FRAME", &cut, 1) == MC_OK);
    dim = mc_add_linear_dimension(d, 0, 0, 100, 30, 50, 60);
    CHECK(mc_get_dimension(d, dim, &m) == MC_OK && NEAR(m, 100));
    dim = mc_add_aligned_dimension(d, 0, 0, 30, 40, 0, 40);
    CHECK(mc_get_dimension(d, dim, &m) == MC_OK && NEAR(m, 50));

    for (i = 0; i < sizeof formats / sizeof formats[0]; ++i) {
        mc_doc* again;
        snprintf(path, sizeof path, "%s/%s", folder, formats[i]);
        CHECK((i < 2 ? mc_save(d, path) : mc_save_dxf(d, path, i == 2 ? "R12" : "2018")) == MC_OK);
        again = mc_open(path);
        CHECK(again != NULL);
        if (again != NULL) {
            mc_entity e = mc_entity_at(again, 0);
            CHECK(mc_type_of(again, e) == MC_LINE && strcmp(text_of(mc_get_layer, again, e), "CUT") == 0);
            CHECK(mc_get_color(again, e) == 0x00FF00);
        }
        mc_close(again);
        remove(path);
    }
    for (i = 0; i < mc_layer_count(d); ++i) {
        mc_layer_name(d, i, name, sizeof name);
        if (strcmp(name, "CUT") == 0) {
            break;
        }
    }
    CHECK(i < mc_layer_count(d));
    CHECK(mc_open("/no/such/file.dxf") == NULL && strlen(mc_last_error()) > 0);
    CHECK(mc_save(d, "/no/such/folder/x.musa") == MC_ERROR_FILE);
    CHECK(mc_save_dxf(d, path, "R9") == MC_ERROR_ARGUMENT);
    mc_close(d);
}

static void blocks(void) {
    mc_doc* d = mc_new();
    mc_entity parts[2];
    mc_entity first;
    mc_entity second;
    double v[5];
    char value[64];
    parts[0] = mc_add_circle(d, 0, 0, 5);
    parts[1] = mc_add_attribute_definition(d, 0, 10, 2.5, "no", "Part number", "P-000");
    CHECK(parts[1] != 0 && mc_type_of(d, parts[1]) == MC_ATTRIBUTE_DEFINITION);
    CHECK(mc_define_block(d, "HOLE", 0, 0, parts, 2) == MC_OK && mc_count(d) == 0);
    CHECK(mc_block_count(d) == 1 && mc_block_name(d, 0, value, sizeof value) == 4 && strcmp(value, "HOLE") == 0);
    first = mc_add_block_reference(d, "hole", 100, 50, 1, 1, 0);
    second = mc_add_block_reference(d, "HOLE", 200, 50, 2, 2, pi / 4);
    CHECK(first != 0 && second != 0 && mc_add_block_reference(d, "NONE", 0, 0, 1, 1, 0) == 0);
    CHECK(mc_get_block_reference(d, second, v) == MC_OK && v[0] == 200 && v[2] == 2 && NEAR(v[4], pi / 4));
    CHECK(strcmp(text_of(mc_get_text, d, first), "HOLE") == 0);
    CHECK(mc_get_attribute(d, first, "NO", value, sizeof value) == 5 && strcmp(value, "P-000") == 0);
    CHECK(mc_set_attribute(d, first, "no", "P-117") == MC_OK);
    CHECK(mc_get_attribute(d, first, "NO", value, sizeof value) == 5 && strcmp(value, "P-117") == 0);
    CHECK(mc_get_attribute(d, second, "NO", value, sizeof value) == 5 && strcmp(value, "P-000") == 0);
    CHECK(mc_set_attribute(d, first, "SIZE", "1") != MC_OK);
    mc_close(d);
}

static void text_check(void) {
    mc_doc* d = mc_new();
    char* json = NULL;
    size_t n = 0;
    int problems = -1;
    mc_add_text(d, 0, 0, 5, 0, "FIRST LABEL");
    CHECK(mc_check(d, 0, &problems, NULL, 0) > 0 && problems == 0);
    mc_add_text(d, 3, 1, 5, 0, "SECOND LABEL");
    n = mc_check(d, 0, &problems, NULL, 0);
    CHECK(problems == 1);
    json = (char*)malloc(n + 1);
    if (json != NULL) {
        CHECK(mc_check(d, 0, NULL, json, n + 1) == n && strlen(json) == n && strstr(json, "SECOND LABEL") != NULL);
    }
    free(json);
    mc_close(d);
}

int main(int argc, char** argv) {
    CHECK(mc_api_version() == MC_API_VERSION && strlen(mc_version()) > 0);
    objects();
    polylines();
    joining_and_trimming();
    changing();
    properties_and_files(argc > 1 ? argv[1] : ".");
    blocks();
    text_check();
    printf("%d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
