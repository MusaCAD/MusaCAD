// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

namespace musacad::modules {

/// What a module's scripts see, over the C API's functions (`mc`) and the program's (`host`).
/// It leaves two tables: cad and ask.
inline constexpr char kPrelude[] = R"lua(
local mc, host = ...
local cad, ask = {}, {}

-- A point is {x = 1, y = 2} or {1, 2}.
local function xy(p)
    if type(p) ~= "table" then error("a point is needed, as {x, y}", 3) end
    local x, y = p.x or p[1], p.y or p[2]
    if type(x) ~= "number" or type(y) ~= "number" then error("a point is needed, as {x, y}", 3) end
    return x, y
end

local Drawing, Entity, reads, writes = {}, {}, {}, {}
Drawing.__index = Drawing

-- The copy of the open drawing is for looking at: a change to it would go nowhere.
local open = setmetatable({}, {__mode = "k"})
for name, f in pairs(mc) do
    local reads = name == "new" or name == "last_error" or name == "count" or name == "entity_at" or name == "type_of" or
                  name == "length" or name:find("^get_")
    if not reads then
        mc[name] = function(doc, ...)
            if open[doc] then error("the open drawing cannot be changed this way: use cad.place and cad.erase", 4) end
            return f(doc, ...)
        end
    end
end

local function entity(d, id)
    if id == 0 then error(mc.last_error(), 3) end
    return setmetatable({drawing = d, id = id}, Entity)
end
local function ok(result)
    if result ~= 0 then error(mc.last_error(), 3) end
end
local function ids(list)
    local out = {}
    for i, e in ipairs(list) do
        if getmetatable(e) ~= Entity then error("a list of objects is needed", 3) end
        out[i] = e.id
    end
    return out
end

function reads.type(e) return mc.type_of(e.drawing.doc, e.id) end
function reads.layer(e) return mc.get_layer(e.drawing.doc, e.id) end
function reads.linetype(e) return mc.get_linetype(e.drawing.doc, e.id) end
function reads.color(e) return mc.get_color(e.drawing.doc, e.id) end
function reads.text(e) return mc.get_text(e.drawing.doc, e.id) end
function reads.length(e) return mc.length(e.drawing.doc, e.id) end
function reads.bounds(e)
    local x1, y1, x2, y2 = mc.get_bounds(e.drawing.doc, e.id)
    if not x1 then error(mc.last_error(), 3) end
    return {x = x1, y = y1}, {x = x2, y = y2}
end
function reads.space(e) return host.space(e.drawing.doc, e.id) end
function reads.position(e)
    local x, y = host.reference(e.drawing.doc, e.id)
    return {x = x, y = y}
end
function reads.scale_factor(e) local _, _, s = host.reference(e.drawing.doc, e.id) return s end
--- Whether a reference is a mirror image.
function reads.mirrored(e)
    local _, _, sx, _, sy = host.reference(e.drawing.doc, e.id)
    return sx * sy < 0
end
function reads.angle(e) local _, _, _, a = host.reference(e.drawing.doc, e.id) return a end
--- The name of a reference's block; for an array, of the block it repeats. "" when it has none.
function reads.block(e) return host.block_name(e.drawing.doc, e.id) end
--- What the object is made of, as a table: its kind and points, radius and so on.
function reads.geometry(e) return host.geometry(e.drawing.doc, e.id) end
--- Its own lineweight in millimetres, or "ByLayer".
function reads.lineweight(e) return host.lineweight(e.drawing.doc, e.id) end
function writes.lineweight(e, v)
    if open[e.drawing.doc] then error("the open drawing cannot be changed this way: use cad.place and cad.erase", 3) end
    host.set_lineweight(e.drawing.doc, e.id, v)
end
function writes.layer(e, v) ok(mc.set_layer(e.drawing.doc, e.id, v)) end
function writes.linetype(e, v) ok(mc.set_linetype(e.drawing.doc, e.id, v)) end
function writes.color(e, v) ok(mc.set_color(e.drawing.doc, e.id, v)) end

local change = {}
local function changed(e, id)
    if id == 0 then error(mc.last_error(), 3) end
    rawset(e, "id", id)
    return e
end
function change:move(dx, dy) return changed(self, mc.move(self.drawing.doc, self.id, dx, dy)) end
function change:rotate(angle, about)
    local x, y = xy(about or {0, 0})
    return changed(self, mc.rotate(self.drawing.doc, self.id, x, y, angle))
end
function change:scale(factor, about)
    local x, y = xy(about or {0, 0})
    return changed(self, mc.scale(self.drawing.doc, self.id, x, y, factor))
end
function change:reverse() return changed(self, mc.reverse(self.drawing.doc, self.id)) end
function change:copy(dx, dy) return entity(self.drawing, mc.copy(self.drawing.doc, self.id, dx or 0, dy or 0)) end
function change:offset(distance) return entity(self.drawing, mc.offset(self.drawing.doc, self.id, distance)) end
function change:delete()
    ok(mc.delete(self.drawing.doc, self.id))
    rawset(self, "id", 0)
end
function change:attribute(tag, value)
    if value == nil then return mc.get_attribute(self.drawing.doc, self.id, tag) end
    ok(mc.set_attribute(self.drawing.doc, self.id, tag, value))
end

--- All of a block reference's attributes: their values by their tags.
function change:attributes() return host.attributes(self.drawing.doc, self.id) end
--- What a block reference holds: a list of objects, each with layer, color (0xRRGGBB), linetype, lineweight (mm),
--- block (the name of the block it is in) and geometry, in the coordinates of the drawing, as the reference places,
--- scales, turns and mirrors it. Blocks inside it are resolved, attributes are texts with a tag, a hatch has loops.
function change:contents() return host.contents(self.drawing.doc, self.id) end

function Entity.__index(e, key)
    if key == "bounds" then return function(s) return reads.bounds(s) end end
    if reads[key] then return reads[key](e) end
    return change[key]
end
function Entity.__newindex(e, key, value)
    if not writes[key] then error("an object's " .. tostring(key) .. " cannot be set", 2) end
    writes[key](e, value)
end
function Entity.__eq(a, b) return a.id == b.id and a.drawing == b.drawing end
Entity.__metatable = Entity -- compared above, and not to be changed

function Drawing:point(p) local x, y = xy(p) return entity(self, mc.add_point(self.doc, x, y)) end
function Drawing:line(a, b)
    local x1, y1 = xy(a)
    local x2, y2 = xy(b)
    return entity(self, mc.add_line(self.doc, x1, y1, x2, y2))
end
function Drawing:circle(c, r) local x, y = xy(c) return entity(self, mc.add_circle(self.doc, x, y, r)) end
function Drawing:arc(c, r, from, to)
    local x, y = xy(c)
    return entity(self, mc.add_arc(self.doc, x, y, r, from, to))
end
function Drawing:polyline(points, options)
    options = options or {}
    local flat = {}
    for _, p in ipairs(points) do
        local x, y = xy(p)
        flat[#flat + 1], flat[#flat + 2] = x, y
    end
    local widths = nil
    if options.widths or options.width then
        widths = {}
        for i = 1, #points do
            local w = options.widths and (options.widths[i] or 0) or options.width
            if type(w) ~= "table" then w = {w, w} end
            widths[2 * i - 1], widths[2 * i] = w[1], w[2]
        end
    end
    return entity(self, mc.add_polyline(self.doc, flat, options.bulges, options.closed or false, widths))
end
function Drawing:ellipse(c, major, ratio, from, to)
    local x, y = xy(c)
    local mx, my = xy(major)
    return entity(self, mc.add_ellipse(self.doc, x, y, mx, my, ratio, from or 0, to or 2 * math.pi))
end
--- The text's align is left, center, right or middle as TEXT's Justify has them, or tl, tc, tr,
--- ml, mc, mr, bl, bc, br: the point is then that of the text's box.
function Drawing:text(p, s, options)
    options = options or {}
    local x, y = xy(p)
    return entity(self, host.add_text(self.doc, x, y, options.height or 2.5, options.angle or 0, tostring(s), options.align or "left"))
end
--- Used by what only a drawing of its own can have: the open drawing cannot be changed so.
local function closed(d, level)
    if open[d.doc] then error("the open drawing cannot be changed this way: use cad.place and cad.erase", level + 1) end
end
local function through(self, ray, base, to)
    closed(self, 2)
    local x, y = xy(base)
    local dx, dy
    if type(to) == "number" then dx, dy = math.cos(to), math.sin(to) else dx, dy = xy(to) dx, dy = dx - x, dy - y end
    return entity(self, host.add_xline(self.doc, ray, x, y, dx, dy))
end
--- A construction line through a point, along an angle (in radians) or through a second point.
function Drawing:xline(base, to) return through(self, false, base, to) end
--- A ray from a point, along an angle or through a second point.
function Drawing:ray(base, to) return through(self, true, base, to) end
--- An ordinate dimension: the x or y of the feature from an origin, on a leader to a point. The axis
--- is "x" or "y"; when it is not given, a leader going more up than across measures x. The origin
--- is {0, 0} unless given, and moves with the drawing when it is placed.
function Drawing:ordinate_dimension(feature, leader_end, options)
    closed(self, 2)
    options = options or {}
    local fx, fy = xy(feature)
    local ex, ey = xy(leader_end)
    local ox, oy = 0, 0
    if options.origin then ox, oy = xy(options.origin) end
    return entity(self, host.add_ordinate(self.doc, fx, fy, ex, ey, ox, oy, options.axis or "auto", options.text or "",
                                          options.tolerance or "none", options.upper, options.lower))
end
--- A hatch of the area round a point, found as HATCH's pick point finds it in the open drawing: nothing
--- when no closed area is round it. It is in the coordinates of the open drawing, so place the drawing at 0, 0.
function Drawing:hatch_at(p, options)
    closed(self, 2)
    options = options or {}
    local x, y = xy(p)
    local id = host.add_hatch_at(self.doc, x, y, options.pattern or "ANSI31", options.scale or 1, options.angle or 0, options.gap or 0)
    if id then return entity(self, id) end
end
--- The area HATCH would find round a point in this drawing (cad.current() is the open one), without
--- drawing anything: {area, perimeter, loops}, the loops being lists of points, the outer one first and
--- then the islands. area is the outer loop less the islands, perimeter is of all of them. Arcs are
--- chords at most 0.00001 from the curve. nil when no closed area is round the point.
function Drawing:area_at(p, options)
    local x, y = xy(p)
    return host.area_at(self.doc, x, y, (options or {}).gap or 0)
end
local function dimension(self, kind, a, b, line, options)
    if open[self.doc] then error("the open drawing cannot be changed this way: use cad.place and cad.erase", 3) end
    options = options or {}
    local x1, y1 = xy(a)
    local x2, y2 = xy(b)
    local x, y = xy(line)
    return entity(self, host.add_dimension(self.doc, kind, x1, y1, x2, y2, x, y, options.text or "", options.tolerance or "none",
                                           options.upper, options.lower))
end
--- The text may have <> in it for what is measured. The tolerance is none, symmetric, limits, basic,
--- reference or deviation, with an upper and a lower value.
function Drawing:linear_dimension(a, b, line, options) return dimension(self, "linear", a, b, line, options) end
function Drawing:aligned_dimension(a, b, line, options) return dimension(self, "aligned", a, b, line, options) end
--- A radius or a diameter dimension of an arc or a circle: its centre, a point on it where the arrow goes,
--- and where the text goes. The text may have <> for the measurement, which comes with R or the diameter sign.
function Drawing:radius_dimension(center, on_arc, text_at, options) return dimension(self, "radius", center, on_arc, text_at, options) end
function Drawing:diameter_dimension(center, on_arc, text_at, options) return dimension(self, "diameter", center, on_arc, text_at, options) end
--- An angular dimension at a vertex, between the rays through a and b. arc_point is a point of the dimension
--- arc: it says which of the two angles is meant (the one it lies in) and how far from the vertex the arc is.
function Drawing:angular_dimension(vertex, a, b, arc_point, options)
    if open[self.doc] then error("the open drawing cannot be changed this way: use cad.place and cad.erase", 2) end
    options = options or {}
    local vx, vy = xy(vertex)
    local ax, ay = xy(a)
    local bx, by = xy(b)
    local px, py = xy(arc_point)
    return entity(self, host.add_angular(self.doc, vx, vy, ax, ay, bx, by, px, py, options.text or "", options.tolerance or "none",
                                         options.upper, options.lower))
end
--- A hatch inside closed objects, the outermost first.
function Drawing:hatch(outline, options)
    if open[self.doc] then error("the open drawing cannot be changed this way: use cad.place and cad.erase", 2) end
    options = options or {}
    if getmetatable(outline) == Entity then outline = {outline} end
    return entity(self, host.add_hatch(self.doc, ids(outline), options.pattern or "ANSI31", options.scale or 1, options.angle or 0))
end
--- How the drawing measures: insunits and unit, lunits and luprec, aunits and auprec, metric.
function Drawing:units() return host.units(self.doc) end
--- What the current dimension style gives: name, text_height, arrow_size, precision, scale (always 1: there
--- is no DIMSCALE on top of the sizes), and the annotation scale as annotation_scale and annotation_factor.
function Drawing:dimension_style() return host.dimension_style(self.doc) end
--- Where the drawing is drawn, to size annotation for the sheet: mode ("model", "paper" or "viewport"), layout
--- (the name, in paper and viewport), viewport_scale (paper mm for one drawing unit, in a viewport) and factor,
--- the drawing units for one millimetre on the sheet: 1 on the paper, 1 / viewport_scale through a viewport,
--- and the annotation scale's own in the model.
function Drawing:annotation() return host.annotation(self.doc) end
function Drawing:attribute(p, tag, value, options)
    options = options or {}
    local x, y = xy(p)
    return entity(self, host.add_attribute(self.doc, x, y, options.height or 2.5, tag, options.prompt or "", value or "",
                                           options.hidden or false, options.align or "left"))
end
--- A layer, with a colour (0xRRGGBB) or with a table of what it has: color, linetype (Continuous, Dashed,
--- Center or Hidden), lineweight (in mm), plot (false for No plot) and description. What is not given stays,
--- or is white, continuous, 0.25 mm and plotted for a new layer.
function Drawing:add_layer(name, options)
    closed(self, 2)
    if type(options) ~= "table" then options = {color = options} end
    ok(mc.add_layer(self.doc, name, options.color or 0xFFFFFF))
    host.set_layer_options(self.doc, name, options.linetype, options.lineweight, options.plot, options.description)
end
--- The layers, in the order of the drawing's list: name, color (0xRRGGBB), linetype, lineweight (mm), on,
--- frozen, locked, plot, description and current. To read only.
function Drawing:layers() return host.layers(self.doc) end
function Drawing:set_layer(name) ok(mc.set_current_layer(self.doc, name)) end
function Drawing:block(name, objects, base)
    local x, y = xy(base or {0, 0})
    ok(mc.define_block(self.doc, name, x, y, ids(objects)))
end
function Drawing:insert(name, p, options)
    options = options or {}
    local x, y = xy(p)
    local s = options.scale or 1
    local e = entity(self, mc.add_block_reference(self.doc, name, x, y, s, options.mirrored and -s or s, options.angle or 0))
    for tag, value in pairs(options.attributes or {}) do e:attribute(tag, tostring(value)) end
    return e
end
function Drawing:join(objects) return entity(self, mc.join(self.doc, ids(objects))) end
function Drawing:group(name, objects) ok(mc.add_to_group(self.doc, name, ids(objects))) end
--- All the objects, or only those of one space: its name, or true for the one that is open.
function Drawing:objects(space)
    if space == true then space = host.space(self.doc) end
    local out = {}
    for i = 1, mc.count(self.doc) do
        local id = mc.entity_at(self.doc, i - 1)
        if not space or host.space(self.doc, id) == space then out[#out + 1] = entity(self, id) end
    end
    return out
end
--- The references to a block, or to every block whose name begins so: "BALLOON_*".
function Drawing:references(name)
    local out = {}
    for i, id in ipairs(host.references(self.doc, name)) do out[i] = entity(self, id) end
    return out
end
--- How many references there are to each block, by its name, in the whole drawing or in one space.
--- The items of an array count too; the blocks inside other blocks only when asked for.
--- With {nested = true} the references inside the blocks count too, multiplied through the nesting.
function Drawing:block_counts(space, options) return host.block_counts(self.doc, space, (options or {}).nested or false) end
--- The object of the open space nearest to a point, and how far it is; only of some kinds when they
--- are given: {"line", "circle"}. With a reach, only one within it, as a pick box picks: not on a locked
--- layer, and a wide polyline by its band. nil when there is none.
function Drawing:nearest(p, kinds, reach)
    local x, y = xy(p)
    local id, distance = host.nearest(self.doc, x, y, kinds, reach)
    if id then return entity(self, id), distance end
end
--- The space that is open, "Model" or a layout's name.
function Drawing:space() return host.space(self.doc) end
Drawing.__metatable = false

--- A new drawing to draw in, put into the open one by cad.place.
function cad.drawing() return setmetatable({doc = mc.new()}, Drawing) end
--- One of the module's own drawings, such as "blocks/frame.musa".
function cad.open(name) return setmetatable({doc = host.open(name)}, Drawing) end
--- Puts a drawing's objects into the open one, its 0, 0 at the point. They come in when the
--- command has ended well, with everything else it does.
function cad.place(d, at)
    if open[d.doc] then error("the open drawing cannot be placed in itself", 2) end
    local x, y = xy(at or {0, 0})
    host.place(d.doc, x, y)
end
--- The open drawing as it is now, to read, with what this run has placed and erased since. Placed objects
--- cannot be erased or changed again: they are not in the drawing yet.
function cad.current()
    local doc = host.current()
    open[doc] = true
    return setmetatable({doc = doc}, Drawing)
end
--- Takes objects of cad.current() out of the open drawing.
function cad.erase(objects)
    host.erase()
    if getmetatable(objects) == Entity then objects = {objects} end
    for _, e in ipairs(objects) do
        if getmetatable(e) ~= Entity or not open[e.drawing.doc] then error("only objects of cad.current() can be erased", 2) end
        host.erase(e.drawing.doc, e.id)
    end
end
--- Gives a dimension of cad.current() another text or tolerance: {text = "<> H7", tolerance = "deviation",
--- upper = 0.021, lower = 0}. What is not given stays.
function cad.set_dimension(e, options)
    if getmetatable(e) ~= Entity or not open[e.drawing.doc] then error("a dimension of cad.current() is needed", 2) end
    host.set_dimension(e.drawing.doc, e.id, options.text, options.tolerance, options.upper, options.lower)
end
--- Gives a block reference of cad.current() another place, size, block or attribute values:
--- {position = p, angle = a, scale = 1, mirrored = false, block = "NAME", attributes = {TAG = "value"}}.
--- What is not given stays, and so do its layer, its properties and its groups; it is the same object
--- to the user and to Undo, but has another number inside the program, so read it again from cad.current().
--- A block that is new is placed by the same run. Needs draw and erase.
function cad.set_reference(e, options)
    if getmetatable(e) ~= Entity or not open[e.drawing.doc] then error("a block reference of cad.current() is needed", 2) end
    options = options or {}
    local x, y
    if options.position then x, y = xy(options.position) end
    local sx, sy
    if options.scale ~= nil or options.mirrored ~= nil then
        local s = options.scale or math.abs(e.scale_factor)
        local turned = options.mirrored
        if turned == nil then turned = e.mirrored end
        sx, sy = s, turned and -s or s
    end
    local values
    if options.attributes then
        values = {}
        for tag, value in pairs(options.attributes) do values[tag] = tostring(value) end
    end
    host.set_reference(e.drawing.doc, e.id, x, y, options.angle, sx, sy, options.block, values)
end
--- Today's date, as 2026-12-31.
function cad.today() return host.today() end
--- Writes a line in the command line.
function cad.echo(text) host.echo(tostring(text)) end

--- Each waits for the user. Enter alone gives the default, or nil.
function ask.point(prompt, options)
    options = options or {}
    local from = nil
    if options.from then from = {xy(options.from)} end
    local x, y = host.ask("point", prompt, from and from[1], from and from[2], options.preview and options.preview.doc)
    if x then return {x = x, y = y} end
end
--- An object of the open drawing: the one the user picks, that point, and the drawing. Only of some
--- kinds when they are given. No object when none is under the pick box.
function ask.object(prompt, kinds)
    local x, y, reach = host.ask("point", prompt)
    if not x then return end
    local at, d = {x = x, y = y}, cad.current()
    local e = d:nearest(at, kinds, reach > 0 and reach or nil)
    if e then return e, at, d end
    return nil, at, d
end
--- Several objects of the open drawing: the ones selected before the command, or what the user takes by
--- clicking them, or by a window (two corners to the right) or a crossing (to the left); W and C choose, Enter
--- ends. Only of some kinds when they are given. The objects, and the drawing; nil for Enter with none.
function ask.objects(prompt, kinds)
    local found = host.ask("objects", prompt, kinds)
    if not found then return end
    local d = cad.current()
    local out = {}
    for i, id in ipairs(found) do out[i] = entity(d, id) end
    return out, d
end
function ask.number(prompt, default) return host.ask("number", prompt, default) end
function ask.text(prompt, default) return host.ask("text", prompt, default) end
function ask.choice(prompt, choices, default) return host.ask("choice", prompt, choices, default) end

--- A window of values: fields = {{key = "width", label = "Width", type = "number", default = 40}, ...},
--- type one of text, number, choice (with choices = {...}) and check. draw(values) can return a
--- drawing to show while they change, and a text to show under it: what the values work out to.
--- An error in it says what is wrong with the values. Without a window each field is asked for at
--- the command line, where a space ends an answer: keep the choices to one word. Gives the values by key, or nil when cancelled.
local function form(title, fields, draw, remake)
    return host.ask("form", title, fields, draw and function(values)
        local d, text = draw(values)
        return d and d.doc, text and tostring(text)
    end, remake)
end
function ask.form(title, fields, draw) return form(title, fields, draw) end
--- A form whose fields depend on its values. fields(values, key) gives them: first with no values,
--- then each time a field with remakes = true has another value, with that field's key. What it
--- gives as the defaults is what the form shows.
function ask.live_form(title, fields, draw) return form(title, fields({}), draw, fields) end
--- How long a text is when drawn at a height.
function cad.text_width(text, height) return host.text_width(tostring(text), height) end
--- True when every character of the text has a glyph in the font of the current text style of the open drawing.
function cad.can_draw(text) return host.can_draw(tostring(text)) end

return cad, ask
)lua";

} // namespace musacad::modules
