<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
<!-- Copyright (C) 2026 Pranay Kiran -->

# Writing a module

A module adds commands and ribbon buttons to Musa CAD. It is a folder, or a zip of one, with a
description and scripts in [Lua](https://www.lua.org/manual/5.4/) 5.4. The same zip works on Linux,
Windows and macOS.

The functions below are new and can still change before the first release that has them.

## The files

```
module.json      what the module is and adds
main.lua         its commands
icons/*.svg      optional
blocks/*.musa    optional: drawings to insert
```

```json
{
  "id": "plates",
  "name": "Plates",
  "version": "1.0",
  "api": 1,
  "license": "MIT",
  "author": "Your name",
  "description": "Draws plates.",
  "homepage": "https://example.org",
  "commands": [
    {"name": "PLATE", "alias": "PLA", "description": "Draws a plate with a hole.", "icon": "icons/plate.svg"}
  ],
  "ribbon": [
    {"tab": "Plates", "panel": "Draw", "commands": ["PLATE"]}
  ]
}
```

`main.lua` gives back a table with a function for each command:

```lua
local function plate(width, height)
    local d = cad.drawing()
    d:polyline({{0, 0}, {width, 0}, {width, height}, {0, height}}, {closed = true})
    d:circle({width / 2, height / 2}, height / 4)
    return d
end

return {
    PLATE = function()
        local width = ask.number("Width", 40)
        local d = plate(width, 20)
        local at = ask.point("Specify corner", {preview = d})
        if at then cad.place(d, at) end
    end,
}
```

## Trying it

Set `MUSACAD_MODULES` to the folder that holds the module's folder, and start Musa CAD:

```
MUSACAD_MODULES=~/my-modules musacad
```

`musacad --script test.scr` runs its commands without a window, which is good for tests. To install
it, use `musacad --module install <zip or folder>`, or Manage > Applications > Modules.

## Asking

Each of these waits for the user. Esc ends the command. Enter alone gives the default, or `nil`.

| Function | Gives |
|---|---|
| `ask.point(prompt, {from = p, preview = drawing})` | A point with `x` and `y`. `from` draws a line to the cursor, `preview` moves a drawing with it |
| `ask.number(prompt, default)` | A number |
| `ask.text(prompt, default)` | A text |
| `ask.choice(prompt, {"Round", "Square"}, default)` | One of the choices |
| `ask.form(title, fields, draw)` | A window of fields; the values by their keys, or `nil` when cancelled |

A form's field is `{key = "width", label = "Width", type = "number", default = 40}`. The type is
`text`, `number`, `choice` (with `choices = {...}`) or `check`. `draw(values)` can return a drawing,
shown beside the fields while they change. In a script the fields are asked for one by one at the
command line, where a space ends an answer, so keep each choice to one word.

## Drawing

`cad.drawing()` makes a drawing in memory, and `cad.open("blocks/frame.musa")` opens one of the
module's own. `cad.place(d, at)` puts its objects into the open drawing with its 0, 0 at the point.
One command is one Undo.

A point is `{x, y}` or `{x = 1, y = 2}`. Angles are in radians, counter-clockwise.

| Function | |
|---|---|
| `d:point(p)`, `d:line(a, b)`, `d:circle(center, radius)` | |
| `d:arc(center, radius, from, to)` | |
| `d:polyline(points, {closed = true, bulges = {...}})` | |
| `d:ellipse(center, major, ratio, from, to)` | `major` is the long axis as a vector |
| `d:text(p, text, {height = 2.5, angle = 0})` | |
| `d:linear_dimension(a, b, line)`, `d:aligned_dimension(a, b, line)` | `line` is a point the dimension line goes through |
| `d:add_layer(name, 0xFF0000)`, `d:set_layer(name)` | |
| `d:attribute(p, tag, value, {height = 2.5, prompt = "..."})` | For a block |
| `d:block(name, objects, base)` | The objects become the block |
| `d:insert(name, p, {scale = 1, angle = 0, attributes = {TAG = "value"}})` | |
| `d:join(objects)`, `d:group(name, objects)`, `d:objects()` | |

Each drawing function gives an object. It has `layer`, `color` and `linetype` to read and set, `text`,
`length` and `type` to read, and `bounds()`, `move(dx, dy)`, `rotate(angle, about)`,
`scale(factor, about)`, `reverse()`, `copy(dx, dy)`, `offset(distance)`, `delete()` and
`attribute(tag, value)`.

`cad.text_width(text, height)` is the length of a text, and `cad.echo(text)` and `print` write a line
in the command line.

A drawing keeps one block of each name. When a block of the same name is there already, the one in
the drawing stays, so give blocks that differ different names.

## What a module cannot do

- Read or write files, use the network, or start programs. `require` finds only the module's own
  scripts.
- Take the name of a command that Musa CAD has.
- Run for more than 5 seconds without asking the user something, or use more than 256 MB.
- Add a new kind of object. Use a block with attributes: the drawing then opens, plots and exports to
  DXF on a computer without the module.
