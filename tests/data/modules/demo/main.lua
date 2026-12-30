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

return commands
