local plate = {}

function plate.draw(width, height)
    local d = cad.drawing()
    d:add_layer("PLATE", 0xFF0000)
    local edge = d:polyline({{0, 0}, {width, 0}, {width, height}, {0, height}}, {closed = true})
    edge.layer = "PLATE"
    d:circle({width / 2, height / 2}, height / 4)
    return d
end

return plate
