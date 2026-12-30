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
function Drawing:text(p, s, options)
    options = options or {}
    local x, y = xy(p)
    return entity(self, mc.add_text(self.doc, x, y, options.height or 2.5, options.angle or 0, tostring(s)))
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
--- A hatch inside closed objects, the outermost first.
function Drawing:hatch(outline, options)
    if open[self.doc] then error("the open drawing cannot be changed this way: use cad.place and cad.erase", 2) end
    options = options or {}
    if getmetatable(outline) == Entity then outline = {outline} end
    return entity(self, host.add_hatch(self.doc, ids(outline), options.pattern or "ANSI31", options.scale or 1, options.angle or 0))
end
function Drawing:attribute(p, tag, value, options)
    options = options or {}
    local x, y = xy(p)
    return entity(self, host.add_attribute(self.doc, x, y, options.height or 2.5, tag, options.prompt or "", value or "",
                                           options.hidden or false, options.align or "left"))
end
function Drawing:add_layer(name, color) ok(mc.add_layer(self.doc, name, color or 0xFFFFFF)) end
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
function Drawing:objects()
    local out = {}
    for i = 1, mc.count(self.doc) do out[i] = entity(self, mc.entity_at(self.doc, i - 1)) end
    return out
end
--- The references to a block, or to every block whose name begins so: "BALLOON_*".
function Drawing:references(name)
    local out = {}
    for i, id in ipairs(host.references(self.doc, name)) do out[i] = entity(self, id) end
    return out
end
--- How many references there are to each block, by its name, in the whole drawing or in one space.
--- The items of an array count too; the blocks inside other blocks do not.
function Drawing:block_counts(space) return host.block_counts(self.doc, space) end
--- The object of the open space nearest to a point, and how far it is; only of some kinds when they
--- are given: {"line", "circle"}. nil when there is none.
function Drawing:nearest(p, kinds)
    local x, y = xy(p)
    local id, distance = host.nearest(self.doc, x, y, kinds)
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
--- The open drawing as it is now, to read. What this run places or erases is not in it.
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
    local e, distance = d:nearest(at, kinds)
    if e and (reach <= 0 or distance <= reach) then return e, at, d end
    return nil, at, d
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

return cad, ask
)lua";

} // namespace musacad::modules
