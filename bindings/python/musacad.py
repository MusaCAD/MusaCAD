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

To work on the drawing that is open in the running Musa CAD, use `connect()`. It has the same
names, needs no library, and each call is one undo step (`with d.transaction():` makes many one):

    d = musacad.connect()
    d.circle((50, 30), 12)
    print([e.type for e in d])

docs/LIVE.md has the details.
"""

import ctypes
import ctypes.util
import os
import sys
from ctypes import POINTER, byref, c_char_p, c_double, c_int, c_int32, c_size_t, c_uint64, c_void_p

__all__ = ["Drawing", "Entity", "MusaCadError", "BY_LAYER", "BY_BLOCK", "version", "connect", "LiveDrawing", "LiveEntity"]

BY_LAYER = -1
BY_BLOCK = -2

_API_VERSION = 1
_TYPES = {
    1: "point", 2: "line", 3: "polyline", 4: "circle", 5: "arc", 6: "spline", 7: "ellipse", 8: "text",
    9: "mtext", 10: "dimension", 11: "block reference", 12: "hatch", 13: "attribute definition",
}


class MusaCadError(Exception):
    """What the library, or the running Musa CAD, says went wrong. From a running Musa CAD it has
    `code` and `kind` too (docs/LIVE.md), and `data`."""

    code = None
    kind = None
    data = None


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


try:
    _lib = _load()
    _library_error = None
except ImportError as _problem:  # connect() needs no library
    _lib = None
    _library_error = _problem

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
if _lib is not None:
    for _name, (_result, _arguments) in _FUNCTIONS.items():
        _function = getattr(_lib, _name)
        _function.restype = _result
        _function.argtypes = _arguments
    if _lib.mc_api_version() < _API_VERSION:
        raise ImportError("The Musa CAD library is older than this module.")


def _need_library():
    if _lib is None:
        raise _library_error


def version():
    """The version of the library."""
    _need_library()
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
        _need_library()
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


# --- The open drawing -------------------------------------------------------------------------
#
# connect() talks to the running Musa CAD over a local socket (a named pipe on Windows): JSON-RPC,
# one message on each line. It needs no library. The program has to allow it: File > Options.

_LIVE_API = "1.0"


def _live_folders():
    if sys.platform == "win32":
        base = os.environ.get("LOCALAPPDATA") or os.path.join(os.path.expanduser("~"), "AppData", "Local")
        return [os.path.join(base, "MusaCAD", "live")]
    folders = []
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    if runtime and sys.platform != "darwin":  # macOS has no runtime folder; the temporary one is used
        folders += [os.path.join(runtime, "musacad"), os.path.join(runtime, "app", "org.musacad.MusaCAD", "musacad")]
    import tempfile
    folders.append(os.path.join(tempfile.gettempdir(), "musacad-%d" % os.geteuid()))
    return folders


def _folder_is_safe(folder):
    """The user's own folder, closed to others: where a socket of someone else is not trusted."""
    if sys.platform == "win32":
        return os.path.isdir(folder)
    import stat
    try:
        info = os.lstat(folder)
    except OSError:
        return False
    return stat.S_ISDIR(info.st_mode) and info.st_uid == os.geteuid() and (info.st_mode & 0o077) == 0


def _alive(pid):
    if sys.platform == "win32":
        # os.kill would end the process there; ask Windows instead.
        import ctypes
        kernel = ctypes.windll.kernel32
        kernel.OpenProcess.restype = ctypes.c_void_p
        handle = kernel.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not handle:
            return kernel.GetLastError() == 5  # access denied: it runs, and is not ours
        code = ctypes.c_ulong()
        ok = kernel.GetExitCodeProcess(ctypes.c_void_p(handle), ctypes.byref(code))
        kernel.CloseHandle(ctypes.c_void_p(handle))
        return bool(ok) and code.value == 259  # STILL_ACTIVE
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except OSError:
        return True
    return True


def instances():
    """The running Musa CADs that allow other programs, the newest first: dicts with `pid`,
    `endpoint`, `version`, `drawing` and `started`."""
    import json
    found = []
    for folder in _live_folders():
        if not os.path.isdir(folder) or not _folder_is_safe(folder):
            continue
        for name in os.listdir(folder):
            if not name.endswith(".json"):
                continue
            try:
                with open(os.path.join(folder, name), encoding="utf-8") as f:
                    info = json.load(f)
                pid = int(info["pid"])
                info["endpoint"]
            except (OSError, ValueError, KeyError, TypeError):
                continue
            if not _alive(pid):
                for stale in (os.path.join(folder, name), info["endpoint"] if sys.platform != "win32" else None):
                    try:
                        if stale:
                            os.remove(stale)
                    except OSError:
                        pass
                continue
            found.append(info)
    found.sort(key=lambda i: i.get("started", 0), reverse=True)
    return found


class _Link:
    """One connection: a request, then its answer."""

    def __init__(self, endpoint, timeout):
        self._buffer = b""
        self._next = 0
        if sys.platform == "win32":
            self._file = open("\\\\.\\pipe\\" + endpoint, "r+b", buffering=0)
            self._socket = None
        else:
            import socket
            self._socket = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            self._socket.settimeout(timeout)
            try:
                self._socket.connect(endpoint)
            except OSError:
                self._socket.close()
                raise
            self._socket.settimeout(None)
            self._file = None

    def close(self):
        for thing in (self._socket, self._file):
            if thing is not None:
                try:
                    thing.close()
                except OSError:
                    pass

    def _read(self):
        data = self._socket.recv(1 << 16) if self._socket is not None else self._file.read(1 << 16)
        if not data:
            raise MusaCadError("The connection to Musa CAD was lost.")
        return data

    def call(self, method, params):
        import json
        self._next += 1
        message = {"jsonrpc": "2.0", "id": self._next, "method": method}
        if params:
            message["params"] = params
        data = json.dumps(message, separators=(",", ":")).encode("utf-8") + b"\n"
        if self._socket is not None:
            self._socket.sendall(data)
        else:
            self._file.write(data)
        while True:
            end = self._buffer.find(b"\n")
            if end < 0:
                self._buffer += self._read()
                continue
            line, self._buffer = self._buffer[:end], self._buffer[end + 1:]
            answer = json.loads(line.decode("utf-8"))
            if answer.get("id") != self._next:
                continue
            if "error" in answer:
                e = answer["error"]
                problem = MusaCadError(e.get("message", "Musa CAD refused it."))
                problem.code = e.get("code")
                problem.data = e.get("data") or {}
                problem.kind = problem.data.get("kind")
                raise problem
            return answer.get("result")


def connect(pid=None, endpoint=None, timeout=5.0):
    """The drawing in front in the running Musa CAD. `pid`: the one with this process number, when
    several run. `endpoint`: the socket's path, when you know it."""
    if endpoint is None:
        choices = [i for i in instances() if pid is None or i["pid"] == pid]
        if not choices:
            raise MusaCadError(
                "No running Musa CAD allows other programs to use its drawings. Start Musa CAD, and in "
                "File > Options switch on \"Let other programs on this computer use the open drawings\" "
                "(or start it with MUSACAD_LIVE=1).")
        problem = None
        for choice in choices:
            try:
                return LiveDrawing(_Link(choice["endpoint"], timeout))
            except OSError as e:
                problem = e
        raise MusaCadError("Musa CAD did not answer: %s" % problem)
    return LiveDrawing(_Link(endpoint, timeout))


def _point(p):
    return [float(p[0]), float(p[1])]


class LiveEntity:
    """An object of the open drawing. It has the names of `Entity`: `type`, `start`, `end`,
    `center`, `radius`, `points`, `layer`, `color` ... What it says is what Musa CAD said when it
    was read; `refresh()` reads it again. Changing it changes the drawing, and the object stays
    this one (its `id` follows when Musa CAD replaces it)."""

    __slots__ = ("drawing", "id", "_data", "_label")

    def __init__(self, drawing, number, data=None, label=None):
        self.drawing = drawing
        self.id = number
        self._data = data
        self._label = label

    def __eq__(self, other):
        return isinstance(other, LiveEntity) and self.drawing is other.drawing and self.id is not None and self.id == other.id

    def __hash__(self):
        return hash(self.id)

    def __repr__(self):
        return "<%s>" % (self._data["type"] if self._data else "object")

    def _ref(self):
        if self.id is not None:
            return self.id
        if self._label is None:
            raise MusaCadError("The object is not in the drawing yet.")
        return "@" + self._label

    def refresh(self):
        if self.id is None:
            raise MusaCadError("The object is not in the drawing yet: it is made when the transaction ends.")
        got = self.drawing._call("objects.get", ids=[self.id])["objects"][0]
        if got is None:
            raise MusaCadError("The object is not in the drawing any more.")
        self._data = got
        return self

    def _get(self, key):
        if self._data is None:
            self.refresh()
        try:
            return self._data[key]
        except KeyError:
            raise MusaCadError("The object has no %s." % key.replace("_", " ")) from None

    @property
    def type(self):
        return self._get("type")

    @property
    def start(self):
        kind = self.type
        if kind == "line":
            return tuple(self._get("start"))
        return self._end_of(0)

    @property
    def end(self):
        if self.type == "line":
            return tuple(self._get("end"))
        return self._end_of(-1)

    def _end_of(self, which):
        kind = self.type
        if kind == "polyline":
            return self.points[0 if self.closed else which]
        if kind == "arc":
            import math
            x, y = self._get("center")
            r = self._get("radius")
            angle = self._get("start_angle") if which == 0 else self._get("end_angle")
            return (x + r * math.cos(angle), y + r * math.sin(angle))
        raise MusaCadError("The object has no ends.")

    @property
    def center(self):
        return tuple(self._get("center"))

    @property
    def radius(self):
        return self._get("radius")

    @property
    def start_angle(self):
        return self._get("start_angle")

    @property
    def end_angle(self):
        return self._get("end_angle")

    @property
    def major_axis(self):
        return tuple(self._get("major_axis"))

    @property
    def ratio(self):
        return self._get("ratio")

    @property
    def points(self):
        if self.type == "line":
            return [self.start, self.end]
        return [tuple(p) for p in self._get("points")]

    @property
    def bulges(self):
        return list(self._get("bulges"))

    @property
    def closed(self):
        return bool(self._get("closed"))

    @property
    def position(self):
        return tuple(self._get("position"))

    @property
    def height(self):
        return self._get("height")

    @property
    def angle(self):
        return self._get("angle")

    @property
    def scale_factors(self):
        return tuple(self._get("scale"))

    @property
    def text(self):
        """Of a text; for a block reference, the block's name."""
        return self._get("name") if self.type == "block reference" else self._get("text")

    @property
    def measurement(self):
        return self._get("measurement")

    @property
    def length(self):
        return self._get("length")

    @property
    def bounds(self):
        """x1, y1, x2, y2"""
        return tuple(self._get("bounds"))

    @property
    def attributes(self):
        """The attributes of a block reference, as a dict."""
        return dict(self._get("attributes"))

    @property
    def layer(self):
        return self._get("layer")

    @layer.setter
    def layer(self, name):
        self._change({"op": "set", "ids": [self._ref()], "layer": name})

    @property
    def color(self):
        """0xRRGGBB, BY_LAYER or BY_BLOCK."""
        c = self._get("color")
        return BY_LAYER if c == "BYLAYER" else BY_BLOCK if c == "BYBLOCK" else c

    @color.setter
    def color(self, value):
        self._change({"op": "set", "ids": [self._ref()], "color": {BY_LAYER: "BYLAYER", BY_BLOCK: "BYBLOCK"}.get(value, value)})

    @property
    def linetype(self):
        return self._get("linetype")

    @linetype.setter
    def linetype(self, name):
        self._change({"op": "set", "ids": [self._ref()], "linetype": name})

    def __getitem__(self, tag):
        return self._get("attributes")[tag]

    def __setitem__(self, tag, value):
        self._change({"op": "set", "ids": [self._ref()], "attributes": {tag: value}})

    def _change(self, op):
        self.drawing._do(op, follow=self)
        self._data = None

    def move(self, dx, dy):
        self._change({"op": "move", "ids": [self._ref()], "delta": [dx, dy]})
        return self

    def rotate(self, angle, about=(0.0, 0.0)):
        self._change({"op": "rotate", "ids": [self._ref()], "angle": angle, "about": _point(about)})
        return self

    def scale(self, factor, about=(0.0, 0.0)):
        self._change({"op": "scale", "ids": [self._ref()], "factor": factor, "about": _point(about)})
        return self

    def reverse(self):
        self._change({"op": "reverse", "ids": [self._ref()]})
        return self

    def delete(self):
        self.drawing._do({"op": "erase", "ids": [self._ref()]})

    def copy(self, dx=0.0, dy=0.0):
        return self.drawing._make({"op": "copy", "ids": [self._ref()], "delta": [dx, dy]})

    def offset(self, distance):
        """To the left of the way it runs; to the right when negative."""
        return self.drawing._make({"op": "offset", "ids": [self._ref()], "distance": distance})

    def trim(self, at, edges):
        """Cuts away the part nearest `at` between the edges. Gives the pieces left."""
        got = self.drawing._do({"op": "trim", "id": self._ref(), "at": _point(at), "edges": [e._ref() for e in edges]}, follow=None)
        return [LiveEntity(self.drawing, i) for i in (got or [])]


class LiveDrawing:
    """The drawing in front in the running Musa CAD. Loop over it for its objects. Each call that
    changes it is one undo step; `with d.transaction():` makes several one."""

    def __init__(self, link):
        self._link = link
        self._pending = None
        self._follow = None
        self._made = None
        self._labels = 0
        self._layer = None
        try:
            hello = self._call("hello", api=_LIVE_API)
        except MusaCadError:
            link.close()
            raise
        self.version = hello["version"]
        self.can_change = hello["can_change"]
        self.mode = hello["mode"]

    def _call(self, method, **params):
        return self._link.call(method, params)

    def close(self):
        self._link.close()

    def __enter__(self):
        return self

    def __exit__(self, *unused):
        self.close()

    # The drawing.
    @property
    def info(self):
        return self._call("drawing.info")

    @property
    def name(self):
        return self.info["name"]

    @property
    def path(self):
        return self.info["path"] or None

    @property
    def drawings(self):
        """The open drawings: dicts with `id`, `name`, `path`, `dirty`, `active`."""
        return self._call("drawings.list")["drawings"]

    def __len__(self):
        return self.info["objects"]

    def objects(self, types=None, layers=None, window=None, limit=None):
        """Objects, filtered by type name, layer name or a window [x1, y1, x2, y2]."""
        found = []
        offset = 0
        while True:
            params = {"offset": offset, "limit": 1000}
            if types:
                params["types"] = list(types)
            if layers:
                params["layers"] = list(layers)
            if window:
                params["window"] = list(window)
            page = self._call("objects.list", **params)
            found += [LiveEntity(self, o["id"], o) for o in page["objects"]]
            if not page.get("more") or (limit is not None and len(found) >= limit):
                return found if limit is None else found[:limit]
            offset = page["next_offset"]

    def __iter__(self):
        return iter(self.objects())

    def get(self, number):
        got = self._call("objects.get", ids=[number])["objects"][0]
        return None if got is None else LiveEntity(self, number, got)

    @property
    def bounds(self):
        extents = self.info.get("extents")
        if extents is None:
            raise MusaCadError("The drawing is empty.")
        return tuple(extents)

    @property
    def layers(self):
        return [l["name"] for l in self._call("layers.list")["layers"]]

    @property
    def blocks(self):
        return [b["name"] for b in self._call("blocks.list")["blocks"]]

    def check(self, lines=False):
        """The `musacad --check` report as a dict."""
        return self._call("drawing.check", lines=bool(lines))

    # Changing it: a request, or with a transaction a list of them sent together.
    def transaction(self, label=None):
        """`with d.transaction():` sends what is done inside as one request: one undo step, and all
        of it or none. The objects made inside have their ids when the block ends."""
        return _Transaction(self, label)

    def _do(self, op, follow=None, label=None):
        if self._pending is not None:
            self._pending.append(op)
            if follow is not None:
                self._follow.append(follow)
            return None
        return self._send([op], [follow] if follow is not None else [], {})

    def _send(self, ops, follow, made, label=None):
        params = {"ops": ops}
        if label:
            params["label"] = label
        got = self._call("edit", **params)
        replaced = got.get("replaced", {})
        for entity in follow:
            entity.id = replaced.get(entity.id, entity.id) if entity.id is not None else None
        for entity, name in made.items():
            if entity._label == name:
                entity.id = got["ids"].get(name)
        for entity in follow:
            if entity.id is None and entity._label in got["ids"]:
                entity.id = got["ids"][entity._label]
        last = got["results"][-1] if got["results"] else {}
        return last.get("ids") or ([last["id"]] if "id" in last else None)

    def _make(self, op):
        """An object made by `op`."""
        if self._layer and "layer" not in op and op["op"] not in ("copy", "offset"):
            op["layer"] = self._layer
        if self._pending is not None:
            self._labels += 1
            name = "t%d" % self._labels
            op["as"] = name
            entity = LiveEntity(self, None, None, name)
            self._pending.append(op)
            self._made[entity] = name
            return entity
        ids = self._send([op], [], {})
        return LiveEntity(self, ids[0] if ids else None)

    # Layers.
    def add_layer(self, name, color=0xFFFFFF):
        self._do({"op": "layer", "name": name, "color": color})

    def set_layer(self, name):
        """The layer new objects go on."""
        self._layer = name

    layer = property(None, set_layer, doc="The layer new objects go on; only to be set.")

    # Making objects.
    def point(self, at):
        return self._make({"op": "point", "position": _point(at)})

    def line(self, start, end):
        return self._make({"op": "line", "start": _point(start), "end": _point(end)})

    def circle(self, center, radius):
        return self._make({"op": "circle", "center": _point(center), "radius": radius})

    def arc(self, center, radius, start_angle, end_angle):
        """Counter-clockwise."""
        return self._make({"op": "arc", "center": _point(center), "radius": radius, "start_angle": start_angle, "end_angle": end_angle})

    def polyline(self, points, bulges=None, closed=False):
        op = {"op": "polyline", "points": [_point(p) for p in points], "closed": bool(closed)}
        if bulges is not None:
            op["bulges"] = [float(b) for b in bulges]
        return self._make(op)

    def ellipse(self, center, major_axis, ratio, start_angle=0.0, end_angle=6.283185307179586, tolerance=None):
        op = {"op": "ellipse", "center": _point(center), "major_axis": _point(major_axis), "ratio": ratio,
              "start_angle": start_angle, "end_angle": end_angle}
        if tolerance is not None:
            op["tolerance"] = tolerance
        return self._make(op)

    def text(self, at, text, height=2.5, angle=0.0):
        return self._make({"op": "text", "position": _point(at), "text": text, "height": height, "angle": angle})

    def linear_dimension(self, first, second, line):
        return self._make({"op": "linear_dimension", "first": _point(first), "second": _point(second), "line": _point(line)})

    def aligned_dimension(self, first, second, line):
        return self._make({"op": "aligned_dimension", "first": _point(first), "second": _point(second), "line": _point(line)})

    def attribute_definition(self, at, tag, value="", prompt="", height=2.5):
        return self._make({"op": "attribute_definition", "position": _point(at), "tag": tag, "value": value, "prompt": prompt, "height": height})

    def join(self, entities):
        """One polyline of lines, arcs and polylines whose ends meet, in place of them."""
        return self._make({"op": "join", "ids": [e._ref() for e in entities]})

    # Blocks.
    def block(self, name, entities, base=(0.0, 0.0)):
        """Makes a block of the objects, which leave the drawing. It joins the drawing's blocks when
        a reference to it is put in (`insert`), in the same transaction."""
        self._do({"op": "block", "name": name, "ids": [e._ref() for e in entities], "base": _point(base)})

    def insert(self, name, at, scale=1.0, angle=0.0, attributes=None):
        factors = list(scale) if isinstance(scale, (tuple, list)) else [scale, scale]
        op = {"op": "insert", "name": name, "position": _point(at), "scale": factors, "angle": angle}
        if attributes:
            op["attributes"] = {str(k): str(v) for k, v in attributes.items()}
        return self._make(op)

    # What only the running program can do.
    def run(self, text):
        """Types the lines at the command line, as a script does, and gives what it said as a list
        of lines. Each command is one undo step."""
        got = self._call("command.run", text=text)
        self.waiting = got.get("waiting")
        return got["output"]

    def cancel(self):
        """Escape."""
        self._call("command.cancel")

    def undo(self, steps=1):
        self._call("undo", steps=steps)

    def redo(self, steps=1):
        self._call("redo", steps=steps)

    @property
    def selection(self):
        """The objects the person has selected."""
        return [LiveEntity(self, i) for i in self._call("selection.get")["ids"]]

    def select(self, entities):
        self._call("selection.set", ids=[e._ref() for e in entities])

    def zoom_extents(self):
        self._call("view.zoom", mode="extents")

    def zoom_window(self, corner, opposite):
        self._call("view.zoom", mode="window", window=[corner[0], corner[1], opposite[0], opposite[1]])

    def save(self, path=None, version=None):
        """To its own file, or as .musa or .dxf by the name's ending. `version`: "R12", "2000" ... "2018"."""
        params = {}
        if path is not None:
            params["path"] = os.fspath(path)
        if version is not None:
            params["version"] = version
        self._call("drawing.save", **params)

    def open(self, path):
        """Opens a file in a new tab and brings it to the front: the object now works on that."""
        self._call("drawings.open", path=os.path.abspath(os.fspath(path)))

    def activate(self, drawing):
        """Brings another open drawing to the front (an id of `drawings`)."""
        self._call("drawings.activate", drawing=drawing)


class _Transaction:
    def __init__(self, drawing, label):
        self._d = drawing
        self._label = label

    def __enter__(self):
        d = self._d
        if d._pending is not None:
            raise MusaCadError("A transaction is already open.")
        d._pending = []
        d._follow = []
        d._made = {}
        return d

    def __exit__(self, kind, value, trace):
        d = self._d
        ops, follow, made = d._pending, d._follow, d._made
        d._pending = d._follow = d._made = None
        if kind is None and ops:
            d._send(ops, follow, made, self._label)
        return False
