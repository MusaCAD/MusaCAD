# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""Read, make and change Musa CAD drawings from Python.

    import musacad

    with musacad.Drawing() as d:
        d.add_layer("CUT", 0xFF0000)
        d.layer = "CUT"
        outline = d.polyline([(0, 0), (100, 0), (100, 60), (0, 60)], closed=True)
        d.circle((50, 30), 12)
        d.save("plate.dxf")

This is one file, with nothing to install but the Musa CAD library: it looks for the library
at MUSACAD_LIBRARY, beside this file, in the lib folder next to this file's folder (as in the
downloaded archive), and then where the system keeps its libraries. Angles are in radians.
docs/C-API.md has the details.
"""

import ctypes
import ctypes.util
import os
import sys
from ctypes import POINTER, byref, c_char_p, c_double, c_int, c_int32, c_size_t, c_uint64, c_void_p

__all__ = ["Drawing", "Entity", "MusaCadError", "BY_LAYER", "BY_BLOCK", "version"]

BY_LAYER = -1
BY_BLOCK = -2

_API_VERSION = 1
_TYPES = {
    1: "point", 2: "line", 3: "polyline", 4: "circle", 5: "arc", 6: "spline", 7: "ellipse", 8: "text",
    9: "mtext", 10: "dimension", 11: "block reference", 12: "hatch", 13: "attribute definition",
}


class MusaCadError(Exception):
    """What the library says went wrong."""


def _load():
    names = {"win32": ["musacad.dll"], "darwin": ["libmusacad.dylib", "libmusacad.0.dylib"]}.get(
        sys.platform, ["libmusacad.so", "libmusacad.so.0"])
    here = os.path.dirname(os.path.abspath(__file__))
    paths = [os.environ["MUSACAD_LIBRARY"]] if os.environ.get("MUSACAD_LIBRARY") else []
    folders = [here, os.path.join(os.path.dirname(here), "lib")]
    paths += [p for p in (os.path.join(f, n) for f in folders for n in names) if os.path.exists(p)]
    if not paths:
        found = ctypes.util.find_library("musacad")
        paths = [found] if found else names
    problem = None
    for path in paths:
        try:
            return ctypes.CDLL(path)
        except OSError as e:
            problem = e
    raise ImportError("The Musa CAD library was not found. Set MUSACAD_LIBRARY to its path. (%s)" % problem)


_lib = _load()

_doc = c_void_p
_ent = c_uint64
_d = c_double
_numbers = POINTER(c_double)
_FUNCTIONS = {
    "mc_api_version": (c_int, []),
    "mc_version": (c_char_p, []),
    "mc_last_error": (c_char_p, []),
    "mc_new": (_doc, []),
    "mc_open": (_doc, [c_char_p]),
    "mc_save": (c_int, [_doc, c_char_p]),
    "mc_save_dxf": (c_int, [_doc, c_char_p, c_char_p]),
    "mc_close": (None, [_doc]),
    "mc_check": (c_size_t, [_doc, c_int, POINTER(c_int), c_char_p, c_size_t]),
    "mc_add_point": (_ent, [_doc, _d, _d]),
    "mc_add_line": (_ent, [_doc, _d, _d, _d, _d]),
    "mc_add_circle": (_ent, [_doc, _d, _d, _d]),
    "mc_add_arc": (_ent, [_doc, _d, _d, _d, _d, _d]),
    "mc_add_polyline": (_ent, [_doc, _numbers, _numbers, c_size_t, c_int]),
    "mc_add_ellipse": (_ent, [_doc] + [_d] * 7),
    "mc_add_ellipse_arcs": (_ent, [_doc] + [_d] * 8),
    "mc_add_text": (_ent, [_doc, _d, _d, _d, _d, c_char_p]),
    "mc_add_linear_dimension": (_ent, [_doc] + [_d] * 6),
    "mc_add_aligned_dimension": (_ent, [_doc] + [_d] * 6),
    "mc_count": (c_size_t, [_doc]),
    "mc_entity_at": (_ent, [_doc, c_size_t]),
    "mc_type_of": (c_int, [_doc, _ent]),
    "mc_get_point": (c_int, [_doc, _ent, _numbers]),
    "mc_get_line": (c_int, [_doc, _ent, _numbers]),
    "mc_get_circle": (c_int, [_doc, _ent, _numbers]),
    "mc_get_arc": (c_int, [_doc, _ent, _numbers]),
    "mc_get_ellipse": (c_int, [_doc, _ent, _numbers]),
    "mc_get_polyline": (c_size_t, [_doc, _ent, _numbers, _numbers, c_size_t, POINTER(c_int)]),
    "mc_get_text_place": (c_int, [_doc, _ent, _numbers]),
    "mc_get_text": (c_size_t, [_doc, _ent, c_char_p, c_size_t]),
    "mc_get_dimension": (c_int, [_doc, _ent, _numbers]),
    "mc_get_bounds": (c_int, [_doc, _ent, _numbers]),
    "mc_is_closed": (c_int, [_doc, _ent]),
    "mc_length": (_d, [_doc, _ent]),
    "mc_set_layer": (c_int, [_doc, _ent, c_char_p]),
    "mc_get_layer": (c_size_t, [_doc, _ent, c_char_p, c_size_t]),
    "mc_set_color": (c_int, [_doc, _ent, c_int32]),
    "mc_get_color": (c_int32, [_doc, _ent]),
    "mc_set_linetype": (c_int, [_doc, _ent, c_char_p]),
    "mc_get_linetype": (c_size_t, [_doc, _ent, c_char_p, c_size_t]),
    "mc_add_to_group": (c_int, [_doc, c_char_p, POINTER(_ent), c_size_t]),
    "mc_layer_count": (c_size_t, [_doc]),
    "mc_layer_name": (c_size_t, [_doc, c_size_t, c_char_p, c_size_t]),
    "mc_add_layer": (c_int, [_doc, c_char_p, c_int32]),
    "mc_set_current_layer": (c_int, [_doc, c_char_p]),
    "mc_define_block": (c_int, [_doc, c_char_p, _d, _d, POINTER(_ent), c_size_t]),
    "mc_block_count": (c_size_t, [_doc]),
    "mc_block_name": (c_size_t, [_doc, c_size_t, c_char_p, c_size_t]),
    "mc_add_block_reference": (_ent, [_doc, c_char_p] + [_d] * 5),
    "mc_get_block_reference": (c_int, [_doc, _ent, _numbers]),
    "mc_add_attribute_definition": (_ent, [_doc, _d, _d, _d, c_char_p, c_char_p, c_char_p]),
    "mc_set_attribute": (c_int, [_doc, _ent, c_char_p, c_char_p]),
    "mc_get_attribute": (c_size_t, [_doc, _ent, c_char_p, c_char_p, c_size_t]),
    "mc_delete": (c_int, [_doc, _ent]),
    "mc_copy": (_ent, [_doc, _ent, _d, _d]),
    "mc_move": (_ent, [_doc, _ent, _d, _d]),
    "mc_rotate": (_ent, [_doc, _ent, _d, _d, _d]),
    "mc_scale": (_ent, [_doc, _ent, _d, _d, _d]),
    "mc_reverse": (_ent, [_doc, _ent]),
    "mc_offset": (_ent, [_doc, _ent, _d]),
    "mc_join": (_ent, [_doc, POINTER(_ent), c_size_t]),
    "mc_trim": (c_int, [_doc, _ent, _d, _d, POINTER(_ent), c_size_t, POINTER(_ent)]),
}
for _name, (_result, _arguments) in _FUNCTIONS.items():
    _function = getattr(_lib, _name)
    _function.restype = _result
    _function.argtypes = _arguments
if _lib.mc_api_version() < _API_VERSION:
    raise ImportError("The Musa CAD library is older than this module.")


def version():
    """The version of the library."""
    return _lib.mc_version().decode()


def _error():
    return MusaCadError(_lib.mc_last_error().decode("utf-8", "replace") or "The Musa CAD library failed.")


def _ok(result):
    if result != 0:
        raise _error()


def _utf8(text):
    return os.fspath(text).encode("utf-8")


def _text(function, *arguments):
    size = function(*arguments, None, 0)
    if size == 0 and _lib.mc_last_error():
        raise _error()
    buffer = ctypes.create_string_buffer(size + 1)
    function(*arguments, buffer, size + 1)
    return buffer.value.decode("utf-8", "replace")


class Entity:
    """An object of a drawing. A line has `start` and `end`, a circle `center` and `radius`, an
    arc also `start_angle` and `end_angle`, a polyline `points`, `bulges` and `closed`."""

    __slots__ = ("drawing", "id")

    def __init__(self, drawing, number):
        self.drawing = drawing
        self.id = number

    def __eq__(self, other):
        return isinstance(other, Entity) and self.drawing is other.drawing and self.id == other.id

    def __hash__(self):
        return hash(self.id)

    def __repr__(self):
        return "<%s>" % self.type

    def _read(self, name, count):
        numbers = (c_double * count)()
        _ok(getattr(_lib, name)(self.drawing._doc, self.id, numbers))
        return tuple(numbers)

    def _changed(self, number):
        if number == 0:
            raise _error()
        self.id = number
        return self

    @property
    def type(self):
        """"line", "circle", "text" and so on; "other" for what the library only keeps."""
        n = _lib.mc_type_of(self.drawing._doc, self.id)
        if n == 0:
            raise _error()
        return _TYPES.get(n, "other")

    # Where it is.
    @property
    def start(self):
        if self.type == "line":
            return self._read("mc_get_line", 4)[:2]
        return self._end_of(0)

    @property
    def end(self):
        if self.type == "line":
            return self._read("mc_get_line", 4)[2:]
        return self._end_of(-1)

    def _end_of(self, which):
        kind = self.type
        if kind == "polyline":
            return self.points[0 if self.closed else which]
        if kind == "arc":
            import math
            x, y, r, start, end = self._read("mc_get_arc", 5)
            angle = start if which == 0 else end
            return (x + r * math.cos(angle), y + r * math.sin(angle))
        raise MusaCadError("The object has no ends.")

    @property
    def center(self):
        kind = self.type
        if kind == "circle":
            return self._read("mc_get_circle", 3)[:2]
        return self._read("mc_get_arc", 5)[:2] if kind == "arc" else self._read("mc_get_ellipse", 7)[:2]

    @property
    def radius(self):
        return self._read("mc_get_circle", 3)[2] if self.type == "circle" else self._read("mc_get_arc", 5)[2]

    @property
    def start_angle(self):
        return self._read("mc_get_arc", 5)[3] if self.type == "arc" else self._read("mc_get_ellipse", 7)[5]

    @property
    def end_angle(self):
        return self._read("mc_get_arc", 5)[4] if self.type == "arc" else self._read("mc_get_ellipse", 7)[6]

    @property
    def major_axis(self):
        return self._read("mc_get_ellipse", 7)[2:4]

    @property
    def ratio(self):
        return self._read("mc_get_ellipse", 7)[4]

    def _polyline(self):
        n = _lib.mc_get_polyline(self.drawing._doc, self.id, None, None, 0, None)
        if n == 0:
            raise _error()
        xy = (c_double * (2 * n))()
        bulges = (c_double * n)()
        closed = c_int()
        _lib.mc_get_polyline(self.drawing._doc, self.id, xy, bulges, n, byref(closed))
        return list(zip(xy[::2], xy[1::2])), list(bulges), closed.value != 0

    @property
    def points(self):
        if self.type == "line":
            return [self.start, self.end]
        return self._polyline()[0]

    @property
    def bulges(self):
        return self._polyline()[1]

    @property
    def closed(self):
        return _lib.mc_is_closed(self.drawing._doc, self.id) != 0

    @property
    def position(self):
        """Of a point, a text or a block reference."""
        kind = self.type
        if kind == "point":
            return self._read("mc_get_point", 2)
        if kind == "block reference":
            return self._read("mc_get_block_reference", 5)[:2]
        return self._read("mc_get_text_place", 4)[:2]

    @property
    def height(self):
        return self._read("mc_get_text_place", 4)[2]

    @property
    def angle(self):
        if self.type == "block reference":
            return self._read("mc_get_block_reference", 5)[4]
        return self._read("mc_get_text_place", 4)[3]

    @property
    def scale_factors(self):
        return self._read("mc_get_block_reference", 5)[2:4]

    @property
    def text(self):
        """Of a text; for a block reference, the block's name."""
        return _text(_lib.mc_get_text, self.drawing._doc, self.id)

    @property
    def measurement(self):
        return self._read("mc_get_dimension", 1)[0]

    @property
    def length(self):
        n = _lib.mc_length(self.drawing._doc, self.id)
        if n < 0:
            raise _error()
        return n

    @property
    def bounds(self):
        """x1, y1, x2, y2"""
        return self._read("mc_get_bounds", 4)

    # What it looks like.
    @property
    def layer(self):
        return _text(_lib.mc_get_layer, self.drawing._doc, self.id)

    @layer.setter
    def layer(self, name):
        _ok(_lib.mc_set_layer(self.drawing._doc, self.id, _utf8(name)))

    @property
    def color(self):
        """0xRRGGBB, BY_LAYER or BY_BLOCK."""
        return _lib.mc_get_color(self.drawing._doc, self.id)

    @color.setter
    def color(self, value):
        _ok(_lib.mc_set_color(self.drawing._doc, self.id, value))

    @property
    def linetype(self):
        return _text(_lib.mc_get_linetype, self.drawing._doc, self.id)

    @linetype.setter
    def linetype(self, name):
        _ok(_lib.mc_set_linetype(self.drawing._doc, self.id, _utf8(name)))

    # The attributes of a block reference: ref["TAG"].
    def __getitem__(self, tag):
        return _text(_lib.mc_get_attribute, self.drawing._doc, self.id, _utf8(tag))

    def __setitem__(self, tag, value):
        _ok(_lib.mc_set_attribute(self.drawing._doc, self.id, _utf8(tag), _utf8(value)))

    # Changes. The object stays this one.
    def move(self, dx, dy):
        return self._changed(_lib.mc_move(self.drawing._doc, self.id, dx, dy))

    def rotate(self, angle, about=(0.0, 0.0)):
        return self._changed(_lib.mc_rotate(self.drawing._doc, self.id, about[0], about[1], angle))

    def scale(self, factor, about=(0.0, 0.0)):
        return self._changed(_lib.mc_scale(self.drawing._doc, self.id, about[0], about[1], factor))

    def reverse(self):
        return self._changed(_lib.mc_reverse(self.drawing._doc, self.id))

    def delete(self):
        _ok(_lib.mc_delete(self.drawing._doc, self.id))

    # These make other objects.
    def copy(self, dx=0.0, dy=0.0):
        return self.drawing._made(_lib.mc_copy(self.drawing._doc, self.id, dx, dy))

    def offset(self, distance):
        """To the left of the way it runs; to the right when negative."""
        return self.drawing._made(_lib.mc_offset(self.drawing._doc, self.id, distance))

    def trim(self, at, edges):
        """Cuts away the part nearest `at` between the edges. Gives the pieces left."""
        left = (_ent * 2)()
        numbers, count = _ids(edges)
        _ok(_lib.mc_trim(self.drawing._doc, self.id, at[0], at[1], numbers, count, left))
        return [Entity(self.drawing, n) for n in left if n != 0]


def _ids(entities):
    entities = list(entities)
    return (_ent * max(1, len(entities)))(*[e.id for e in entities]), len(entities)


class Drawing:
    """A drawing: a new one, or the .musa or .dxf file at `path`. Loop over it for its objects."""

    def __init__(self, path=None):
        self._doc = None
        doc = _lib.mc_new() if path is None else _lib.mc_open(_utf8(path))
        if not doc:
            raise _error()
        self._doc = doc

    def close(self):
        if self._doc:
            _lib.mc_close(self._doc)
            self._doc = None

    def __del__(self):
        self.close()

    def __enter__(self):
        return self

    def __exit__(self, *unused):
        self.close()

    def __len__(self):
        return _lib.mc_count(self._doc)

    def __iter__(self):
        """The objects there are now, in the order they are drawn."""
        return iter([Entity(self, _lib.mc_entity_at(self._doc, i)) for i in range(len(self))])

    def _made(self, number):
        if number == 0:
            raise _error()
        return Entity(self, number)

    def save(self, path, version=None):
        """As .musa or .dxf, by the name's ending. `version`: "R12", "2000" ... "2018"."""
        if version is None:
            _ok(_lib.mc_save(self._doc, _utf8(path)))
        else:
            _ok(_lib.mc_save_dxf(self._doc, _utf8(path), _utf8(version)))

    def check(self, lines=False):
        """The `musacad --check` report as a dict: texts that overlap, are cut off or unreadable."""
        import json
        return json.loads(_text(_lib.mc_check, self._doc, int(lines), None))

    # Making objects.
    def point(self, at):
        return self._made(_lib.mc_add_point(self._doc, at[0], at[1]))

    def line(self, start, end):
        return self._made(_lib.mc_add_line(self._doc, start[0], start[1], end[0], end[1]))

    def circle(self, center, radius):
        return self._made(_lib.mc_add_circle(self._doc, center[0], center[1], radius))

    def arc(self, center, radius, start_angle, end_angle):
        """Counter-clockwise."""
        return self._made(_lib.mc_add_arc(self._doc, center[0], center[1], radius, start_angle, end_angle))

    def polyline(self, points, bulges=None, closed=False):
        points = list(points)
        xy = (c_double * max(1, 2 * len(points)))(*[c for p in points for c in (p[0], p[1])])
        if bulges is not None:
            bulges = list(bulges)
            bulges = (c_double * max(1, len(points)))(*(bulges + [0.0] * (len(points) - len(bulges))))
        return self._made(_lib.mc_add_polyline(self._doc, xy, bulges, len(points), int(closed)))

    def ellipse(self, center, major_axis, ratio, start_angle=0.0, end_angle=6.283185307179586, tolerance=None):
        """With a `tolerance`, a polyline of circular arcs no farther than that from it."""
        numbers = (center[0], center[1], major_axis[0], major_axis[1], ratio, start_angle, end_angle)
        if tolerance is None:
            return self._made(_lib.mc_add_ellipse(self._doc, *numbers))
        return self._made(_lib.mc_add_ellipse_arcs(self._doc, *numbers, tolerance))

    def text(self, at, text, height=2.5, angle=0.0):
        return self._made(_lib.mc_add_text(self._doc, at[0], at[1], height, angle, _utf8(text)))

    def linear_dimension(self, first, second, line):
        """Along x or y; `line` is where the dimension line goes."""
        return self._made(_lib.mc_add_linear_dimension(self._doc, *first[:2], *second[:2], *line[:2]))

    def aligned_dimension(self, first, second, line):
        return self._made(_lib.mc_add_aligned_dimension(self._doc, *first[:2], *second[:2], *line[:2]))

    def join(self, entities):
        """One polyline of lines, arcs and polylines whose ends meet, in place of them."""
        numbers, count = _ids(entities)
        return self._made(_lib.mc_join(self._doc, numbers, count))

    def group(self, name, entities):
        numbers, count = _ids(entities)
        _ok(_lib.mc_add_to_group(self._doc, _utf8(name), numbers, count))

    @property
    def bounds(self):
        numbers = (c_double * 4)()
        _ok(_lib.mc_get_bounds(self._doc, 0, numbers))
        return tuple(numbers)

    # Layers.
    @property
    def layers(self):
        return [_text(_lib.mc_layer_name, self._doc, i) for i in range(_lib.mc_layer_count(self._doc))]

    def add_layer(self, name, color=0xFFFFFF):
        _ok(_lib.mc_add_layer(self._doc, _utf8(name), color))

    def set_layer(self, name):
        """The layer new objects go on."""
        _ok(_lib.mc_set_current_layer(self._doc, _utf8(name)))

    layer = property(None, set_layer, doc="The layer new objects go on; only to be set.")

    # Blocks.
    @property
    def blocks(self):
        return [_text(_lib.mc_block_name, self._doc, i) for i in range(_lib.mc_block_count(self._doc))]

    def block(self, name, entities, base=(0.0, 0.0)):
        """Makes a block of the objects, which leave the drawing."""
        numbers, count = _ids(entities)
        _ok(_lib.mc_define_block(self._doc, _utf8(name), base[0], base[1], numbers, count))

    def insert(self, name, at, scale=1.0, angle=0.0, attributes=None):
        x, y = scale if isinstance(scale, (tuple, list)) else (scale, scale)
        ref = self._made(_lib.mc_add_block_reference(self._doc, _utf8(name), at[0], at[1], x, y, angle))
        for tag, value in (attributes or {}).items():
            ref[tag] = value
        return ref

    def attribute_definition(self, at, tag, value="", prompt="", height=2.5):
        return self._made(_lib.mc_add_attribute_definition(self._doc, at[0], at[1], height, _utf8(tag), _utf8(prompt),
                                                           _utf8(value)))
