local plate = require "parts.plate"
local commands = {}

function commands.DEMOPLATE()
    local width = ask.number("Width", 40)
    local d = plate.draw(width, 20)
    local at = ask.point("Specify corner", {preview = d})
    if not at then return end
    cad.place(d, at)
    cad.echo("placed")
end

function commands.DEMOASK()
    local p = ask.point("Specify first point")
    local q = ask.point("Specify next point", {from = p})
    local kind = ask.choice("Kind", {"Round", "Rectangular", "None"}, "Round")
    local note = ask.text("Note", "none")
    print(string.format("%g,%g %g,%g %s %s", p.x, p.y, q.x, q.y, kind, note))
end

function commands.DEMOFORM()
    local v = ask.form("Plate", {
        {key = "width", label = "Width", type = "number", default = 40},
        {key = "note", label = "Note", default = "steel"},
        {key = "hole", label = "Hole", type = "choice", choices = {"Round", "Square"}},
        {key = "red", label = "Red", type = "check", default = true},
    }, function(values) return plate.draw(values.width, 20) end)
    if not v then print("cancelled") return end
    print(string.format("%g %s %s %s", v.width, v.note, v.hole, v.red))
end

function commands.DEMOPICKFORM()
    local at = ask.point("Select the next dimension")
    if not at then return end
    local v = ask.form("Dimension text", {{key = "text", label = "Text", default = "<>"}})
    if not v then print("cancelled") return end
    print("text " .. v.text)
end

function commands.DEMOLIVE()
    local function fields(values, key)
        local list = {{key = "shape", label = "Shape", type = "choice", choices = {"Round", "Square"}, default = values.shape or "Round", remakes = true}}
        if list[1].default == "Round" then
            list[2] = {key = "radius", label = "Radius", type = "number", default = values.radius or 5}
        else
            list[2] = {key = "side", label = "Side", type = "number", default = 10}
            list[3] = {key = "turn", label = "Turn " .. (key or "none"), type = "number", default = 0}
        end
        return list
    end
    local v = ask.live_form("Shape", fields, function(values)
        local size = values.radius or values.side
        if size <= 0 then error("The size must be more than 0.", 0) end
        local d = cad.drawing()
        d:circle({0, 0}, size)
        return d, "Size " .. size
    end)
    if not v then print("cancelled") return end
    print(string.format("%s %g", v.shape, v.radius or v.side))
    local d = cad.drawing()
    d:block("HALF", {d:arc({0, 0}, v.radius or v.side, 0, 2)})
    local turned, plain = d:insert("HALF", {0, 0}, {mirrored = true}), d:insert("HALF", {0, 0})
    print(string.format("mirrored %s %s", turned.mirrored, plain.mirrored))
end

function commands.DEMOTAG()
    local next = 1
    for _, r in ipairs(cad.current():references("DEMOTAG_*")) do
        next = math.max(next, tonumber(r:attributes().ITEM) + 1)
    end
    local at = ask.point("Specify place")
    local d = cad.drawing()
    d:block("DEMOTAG_1", {
        d:circle({0, 0}, 5),
        d:attribute({0, 0}, "ITEM", "", {align = "middle"}),
        d:attribute({0, 0}, "MATERIAL", "", {hidden = true}),
    })
    d:insert("DEMOTAG_1", {0, 0}, {attributes = {ITEM = next, MATERIAL = "steel"}})
    cad.place(d, at)
end

function commands.DEMOTAGS()
    local d = cad.current()
    local tags = d:references("demotag_1")
    for _, r in ipairs(tags) do
        local a = r:attributes()
        print(string.format("%s %s %g,%g %s", a.ITEM, a.MATERIAL, r.position.x, r.position.y, r.space))
    end
    print("other " .. #d:references("DEMOTAG") .. " in " .. d:space())
    print(pcall(function() d:line({0, 0}, {1, 1}) end) and "changed the copy" or "only to read")
    cad.erase(tags)
    if ask.choice("Then", {"End", "Fail"}, "End") == "Fail" then error("on purpose") end
end

function commands.DEMOCOUNT()
    local d = cad.current()
    for _, space in ipairs({"all", d:space()}) do
        local list = {}
        for block, n in pairs(d:block_counts(space ~= "all" and space or nil)) do list[#list + 1] = block .. "=" .. n end
        table.sort(list)
        print(space .. ": " .. table.concat(list, " "))
    end
    for _, r in ipairs(d:references("*")) do print("shows [" .. r.block .. "]") end
    print(pcall(d.block_counts, d, "Nowhere") and "found" or "no such layout")
end

function commands.DEMONEST()
    local d = cad.drawing()
    d:block("NBOLT", {d:circle({0, 0}, 1)})
    d:block("NWASHER", {d:circle({0, 0}, 2), d:insert("NBOLT", {0, 0})})
    d:block("NUNIT", {d:insert("NWASHER", {0, 0}), d:insert("NWASHER", {10, 0}), d:insert("NBOLT", {20, 0})})
    d:block("NPLATE", {d:insert("NUNIT", {0, 0}), d:insert("NUNIT", {0, 30}), d:insert("NBOLT", {40, 0})})
    d:insert("NPLATE", {0, 0})
    d:insert("NPLATE", {100, 0})
    d:insert("NBOLT", {200, 0})
    cad.place(d, {0, 0})
end

function commands.DEMONESTCOUNT()
    local function list(counts)
        local out = {}
        for block, n in pairs(counts) do out[#out + 1] = block .. "=" .. n end
        table.sort(out)
        return table.concat(out, " ")
    end
    local d = cad.current()
    print("top " .. list(d:block_counts()))
    print("nested " .. list(d:block_counts(nil, {nested = true})))
    print("model " .. list(d:block_counts("Model", {nested = true})))
end

function commands.DEMOWIDE()
    local d = cad.drawing()
    d:block("DEMOWIDE", {
        d:polyline({{-1, 0}, {1, 0}}, {closed = true, bulges = {1, 1}, width = 2}),
        d:polyline({{5, 0}, {8, 0}, {20, 0}}, {widths = {{0, 2}}}),
    })
    d:insert("DEMOWIDE", {0, 0})
    cad.place(d, {0, 0})
    print(pcall(d.polyline, d, {{0, 0}, {1, 0}}, {width = -1}) and "took it" or "no such width")
end

function commands.DEMOFIT()
    local e, at, d = ask.object("Pick a dimension", {"dimension"})
    if not e then print("nothing there") return end
    local g = e.geometry
    print(string.format("%s %s %g [%s] at %g,%g", g.kind, g.type, g.measurement, g.text, at.x, at.y))
    local near = d:nearest({at.x, at.y + 100}, {"circle"})
    print(near and "a circle" or "no circle")
    cad.set_dimension(e, {text = "<> H7", tolerance = "deviation", upper = 0.021, lower = 0})
end

function commands.DEMOSHAPES()
    local d = cad.drawing()
    local edge = d:line({0, 0}, {40, 0})
    edge.lineweight = 0.35
    local ring = d:circle({20, 20}, 10)
    local g = ring.geometry
    print(string.format("%s %g,%g r%g; %s %g", g.kind, g.center.x, g.center.y, g.radius, edge.geometry.kind, edge.lineweight))
    d:linear_dimension({0, 0}, {40, 0}, {20, -10}, {text = "<> h6", tolerance = "symmetric", upper = 0.1})
    d:hatch(ring, {pattern = "ansi31", scale = 2, angle = 0})
    print(pcall(d.hatch, d, ring, {pattern = "NOSUCH"}) and "any pattern" or "no such pattern")
    print(pcall(d.linear_dimension, d, {0, 0}, {1, 0}, {0, 1}, {tolerance = "wide"}) and "any tolerance" or "no such tolerance")
    print(cad.today():match("^%d%d%d%d%-%d%d%-%d%d$") and "a date" or "not a date")
    cad.place(d, {100, 0})
end

function commands.DEMOOUTSIDE()
    cad.place(cad.open("outside.musa"), {0, 0})
end

function commands.DEMOHALF()
    cad.place(plate.draw(10, 10), {0, 0})
    ask.point("Specify next")
    error("half way")
end

function commands.DEMOBAD()
    local d = cad.drawing()
    d:line({0, 0}, "here")
end

function commands.DEMOLOOP()
    while true do pcall(function() while true do end end) end
end

function commands.DEMOFULL()
    local t = {}
    while true do t[#t + 1] = string.rep("x", 1 << 20) end
end

function commands.DEMOSAFE()
    local found = {}
    for _, name in ipairs({"io", "os", "debug", "package", "load", "loadfile", "dofile", "coroutine"}) do
        if _G[name] then found[#found + 1] = name end
    end
    if string.dump then found[#found + 1] = "string.dump" end
    if pcall(cad.open, "../secret.musa") then found[#found + 1] = "a file outside" end
    if pcall(require, "...secret") then found[#found + 1] = "a script outside" end
    print("found: " .. table.concat(found, " "))
end

function commands.DEMOTEXT()
    local d = cad.drawing()
    for i, align in ipairs({"left", "center", "right", "middle", "mc"}) do
        d:text({0, -10 * i}, "T" .. align, {height = 2.5, align = align})
    end
    local plain = d:text({0, 10}, "plain")
    local named = {}
    for i, e in ipairs(d:objects()) do named[i] = e.geometry.align end
    print(table.concat(named, " "))
    print(pcall(d.text, d, {0, 0}, "x", {align = "diagonal"}) and "any align" or "no such align")
    cad.place(d, {0, 0})
end

function commands.DEMOLINES()
    local d = cad.drawing()
    local x, r = d:xline({10, 10}, math.pi / 2), d:ray({0, 0}, {3, 4})
    local gx, gr = x.geometry, r.geometry
    print(string.format("%s %g,%g %.3f,%.3f", gx.kind, gx.base.x, gx.base.y, gx.direction.x, gx.direction.y))
    print(string.format("%s %.3f,%.3f %.4f", gr.kind, gr.direction.x, gr.direction.y, gr.angle))
    print(pcall(d.xline, d, {1, 1}, {1, 1}) and "any direction" or "needs a direction")
    cad.place(d, {100, 0})
end

function commands.DEMOSEEN()
    local c = cad.current()
    for _, e in ipairs(c:objects()) do
        local g = e.geometry
        if g.kind == "xline" or g.kind == "ray" then print(string.format("%s at %g,%g", g.kind, g.base.x, g.base.y)) end
    end
    local near, distance = c:nearest({105, 50}, {"xline"})
    print(string.format("nearest %s %g", near.geometry.kind, distance))
    print((c:nearest({105, 50}, {"ray"}, 5) and "a ray" or "ray not near") .. " " .. #c:objects(true))
end

function commands.DEMOORD()
    local d = cad.drawing()
    local a = d:ordinate_dimension({30, 40}, {30, 60}, {origin = {10, 10}})
    local b = d:ordinate_dimension({30, 40}, {50, 40}, {origin = {10, 10}, text = "<> mm"})
    local c = d:ordinate_dimension({30, 40}, {35, 45}, {axis = "y", origin = {10, 10}})
    for _, e in ipairs({a, b, c}) do
        local g = e.geometry
        print(string.format("%s %s %g %g,%g", g.type, g.axis, g.measurement, g.origin.x, g.origin.y))
    end
    print(pcall(d.ordinate_dimension, d, {0, 0}, {0, 0}) and "any leader" or "needs a leader")
    cad.place(d, {0, 0})
end

function commands.DEMOUNITS()
    local d = cad.current()
    local u, s = d:units(), d:dimension_style()
    print(string.format("%d %s %d %d %s", u.insunits, u.unit, u.lunits, u.luprec, tostring(u.metric)))
    print(string.format("%s %g %g %g %s %g", s.name, s.text_height, s.arrow_size, s.scale, s.annotation_scale, s.annotation_factor))
end

function commands.DEMOHATCHAT()
    local at = ask.point("Specify a point inside")
    local d = cad.drawing()
    local h = d:hatch_at(at, {pattern = "ansi31", scale = 2})
    if not h then print("no area") return end
    print("hatched")
    cad.place(d, {0, 0})
end

function commands.DEMOAREA()
    local at = ask.point("Specify a point inside")
    local a = cad.current():area_at(at)
    if not a then print("no area") return end
    print(string.format("area %.3f perimeter %.3f loops %d of %d,%d", a.area, a.perimeter, #a.loops, #a.loops[1], #a.loops[2]))
end

function commands.DEMOHATCHLOOPS()
    for _, e in ipairs(cad.current():objects()) do
        local g = e.geometry
        if g.loops then print(string.format("hatch %s %g loops %d first %d", g.kind .. " " .. g.pattern, g.scale, #g.loops, #g.loops[1])) end
    end
end

function commands.DEMOLAYER()
    local d = cad.drawing()
    d:add_layer("NOPLOT", {color = 0xFF0000, linetype = "dashed", lineweight = 0.35, plot = false, description = "Notes for the drafter"})
    d:add_layer("PLAIN", 0x00FF00)
    print((pcall(d.add_layer, d, "BAD", {linetype = "NOSUCH"})) and "any linetype" or "no such linetype")
    print((pcall(d.add_layer, d, "BAD", {lineweight = 5})) and "any lineweight" or "lineweight too wide")
    d:set_layer("NOPLOT")
    d:line({0, 0}, {10, 0})
    d:set_layer("PLAIN")
    d:line({0, 5}, {10, 5})
    cad.place(d, {0, 0})
end

function commands.DEMOLAYERS()
    for _, l in ipairs(cad.current():layers()) do
        print(string.format("layer %s %06X %s %g on=%s frozen=%s locked=%s plot=%s current=%s [%s]", l.name, l.color, l.linetype, l.lineweight,
                            tostring(l.on), tostring(l.frozen), tostring(l.locked), tostring(l.plot), tostring(l.current), l.description))
    end
end

function commands.DEMOANNOT()
    local a = cad.current():annotation()
    print(string.format("annotation %s %s %s %g", a.mode, tostring(a.layout), tostring(a.viewport_scale), a.factor))
end

function commands.DEMOROUND()
    local d = cad.drawing()
    local r = d:radius_dimension({0, 0}, {10, 0}, {25, 5})
    local o = d:diameter_dimension({50, 0}, {50, 8}, {60, 20}, {text = "<> H7", tolerance = "symmetric", upper = 0.1})
    -- 60 degrees, the arc in it; and the same rays with the arc on the other side: 300
    local a = d:angular_dimension({100, 0}, {110, 0}, {105, 8.660254}, {108, 3})
    local b = d:angular_dimension({100, 0}, {110, 0}, {105, 8.660254}, {92, -3})
    for _, e in ipairs({r, o, a, b}) do
        local g = e.geometry
        print(string.format("%s %s %.3f c=%s r=%s arc=%s", g.kind, g.type, g.measurement, tostring(g.center and g.center.x), tostring(g.radius), tostring(g.arc_radius)))
    end
    print((pcall(d.radius_dimension, d, {0, 0}, {0, 0}, {5, 5})) and "any radius" or "radius needs a point on the arc")
    print((pcall(d.angular_dimension, d, {0, 0}, {1, 0}, {2, 0}, {1, 1})) and "any angle" or "angle needs two rays")
    cad.place(d, {0, 0})
end

function commands.DEMOROUNDSET()
    for _, e in ipairs(cad.current():objects()) do
        if e.geometry.kind == "dimension" then cad.set_dimension(e, {text = "changed <>"}) end
    end
end

function commands.DEMOPARTS()
    local d = cad.drawing()
    d:add_layer("PARTS", {color = 0x00FF00, linetype = "Dashed"})
    d:add_layer("SHEET", 0x0000FF)
    d:block("PBOLT", {d:line({0, 0}, {1, 0})})
    d:set_layer("PARTS")
    local line = d:line({0, 0}, {10, 0})
    d:set_layer("0")
    local pieces = {line, d:circle({5, 5}, 2), d:arc({0, 0}, 4, 0, math.pi / 2), d:text({1, 1}, "HELLO", {height = 1}),
                    d:attribute({0, -3}, "ITEM", "none", {height = 1}), d:insert("PBOLT", {10, 0}),
                    d:polyline({{0, 0}, {4, 0}, {4, 4}}, {bulges = {0, 1}, closed = false})}
    local square = d:polyline({{20, 0}, {24, 0}, {24, 4}, {20, 4}}, {closed = true})
    pieces[#pieces + 1] = square
    pieces[#pieces + 1] = d:hatch(square, {pattern = "ANSI31", scale = 2, angle = 0})
    d:block("PPLATE", pieces)
    d:set_layer("SHEET")
    local first = d:insert("PPLATE", {0, 0}, {scale = 2, angle = math.pi / 2, attributes = {ITEM = "7"}})
    first.color = 0xFF0000
    local second = d:insert("PPLATE", {0, 0}, {mirrored = true})
    cad.place(d, {100, 50})
end

function commands.DEMOCONTENTS()
    local refs = cad.current():references("PPLATE")
    table.sort(refs, function(a, b) return a:attributes().ITEM < b:attributes().ITEM end)
    for n, r in ipairs(refs) do
        for _, o in ipairs(r:contents()) do
            local g = o.geometry
            local where = g.a and string.format("%g,%g to %g,%g", g.a.x, g.a.y, g.b.x, g.b.y)
                or g.position and string.format("%g,%g h%g a%.4f %s", g.position.x, g.position.y, g.height, g.angle, g.text)
                or g.center and string.format("%g,%g r%g %s", g.center.x, g.center.y, g.radius, g.from and string.format("%.4f %.4f", g.from, g.to) or "")
                or g.loops and string.format("%d loops of %d %s %g %.4f", #g.loops, #g.loops[1], g.pattern, g.scale, g.angle)
                or g.points and string.format("%d points %s %s", #g.points, tostring(g.closed), table.concat(g.bulges, " "))
            print(string.format("part%d %s %s %06X %s %s [%s]", n, g.kind, o.layer, o.color, o.linetype, o.block, where))
        end
    end
end

function commands.DEMOGLYPH()
    print(string.format("glyphs %s %s %s", tostring(cad.can_draw("Bolt M6 x 10")), tostring(cad.can_draw("\u{4E2D}")), tostring(cad.can_draw(""))))
end

function commands.DEMOCOMBO()
    local v = ask.form("Part", {
        {key = "material", label = "Material", type = "combo", choices = {"Steel", "Brass"}, default = "Steel"},
        {key = "note", label = "Note", type = "combo"},
    })
    if not v then print("cancelled") return end
    print("combo [" .. v.material .. "] [" .. v.note .. "]")
end

function commands.DEMOPICK()
    local list = ask.objects("Select blocks and circles", {"block", "circle"})
    if not list then print("none") return end
    local kinds = {}
    for i, e in ipairs(list) do kinds[i] = e.geometry.kind end
    table.sort(kinds)
    print(#list .. " " .. table.concat(kinds, ","))
end

function commands.DEMOSET()
    local e = ask.object("Pick a tag", {"block"})
    if not e then print("nothing there") return end
    cad.set_reference(e, {position = {e.position.x + 10, e.position.y}, angle = math.pi / 2, attributes = {ITEM = "9"}})
end

function commands.DEMOSWAP()
    local e = ask.object("Pick a tag", {"block"})
    local d = cad.drawing()
    d:block("DEMOTAG_2", {d:circle({0, 0}, 8), d:attribute({0, 0}, "ITEM", "", {align = "middle"})})
    d:insert("DEMOTAG_2", {0, 0}, {attributes = {ITEM = "x"}})
    cad.place(d, {200, 200})
    cad.set_reference(e, {block = "DEMOTAG_2"})
end

function commands.DEMOSEE()
    local d = cad.drawing()
    d:block("DEMOSEEN_1", {d:circle({0, 0}, 3)})
    d:insert("DEMOSEEN_1", {0, 0})
    print("before " .. #cad.current():references("DEMOSEEN_1"))
    cad.place(d, {5, 6})
    local c = cad.current()
    local seen = c:references("DEMOSEEN_1")
    print(string.format("after %d at %g,%g", #seen, seen[1].position.x, seen[1].position.y))
    print(pcall(cad.erase, seen) and "erased" or "not in the drawing yet")
    cad.erase(c:references("DEMOTAG_1"))
    print("tags " .. #cad.current():references("DEMOTAG_1"))
end

return commands
