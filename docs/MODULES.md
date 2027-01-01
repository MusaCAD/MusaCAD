<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
<!-- Copyright (C) 2026 Pranay Kiran -->

# Writing a module

A module adds commands and ribbon buttons to Musa CAD. It is a folder, or a zip of one, with a
description and scripts in [Lua](https://www.lua.org/manual/5.4/) 5.4. The same zip works on Linux,
Windows and macOS.

A module is written for a version of the **Module API**, now 1.0, and runs in every later 1.x. The
version of Lua is not part of that promise: it can change under the same API, so do not depend on
one. `cad.api` has the version of the running program.

The functions below are new and can still change before the first release that has them.
[Why Lua, and what stays open](modules-language-decision.md).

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
  "api": "1.0",
  "capabilities": ["draw"],
  "license": "MIT",
  "author": "Your name",
  "description": "Draws plates.",
  "homepage": "https://example.org",
  "icon": "icons/plates.svg",
  "commands": [
    {"name": "PLATE", "alias": "PLA", "description": "Draws a plate with a hole.", "icon": "icons/plate.svg"}
  ],
  "ribbon": [
    {"tab": "Plates", "panel": "Draw", "commands": ["PLATE"]}
  ]
}
```

`icon` is the module's picture in the Modules window, up to 32 KB. `currentColor` in it becomes white,
on a coloured tile that the program picks. Without it the window shows the icon of the first
command, or else the first letter of the name.

A command can have a `label`, its words on the ribbon, such as `"label": "Plate with Hole"`. A panel
can also say how its buttons look, by the names of their commands:

```json
{"tab": "Plates", "panel": "Draw", "commands": ["PLATE", "SLOT", "PLATELIST", "PLATECHECK"],
 "small": ["SLOT", "PLATELIST", "PLATECHECK"],
 "more": ["PLATECHECK"],
 "menus": {"PLATE": [{"label": "Round Plate", "answers": ["Round"]},
                     {"label": "Square Plates", "menu": [{"label": "With a Slot", "command": "SLOT"}]}]}}
```

- `small`: a small icon beside the label, three in a column. The others are large.
- `more`: behind the arrow in the panel's title.
- `menus`: a button's menu. An entry is the name of a command, or a table with a `label`, the
  `command` when it is another than the button's, and the `answers` it starts with. In a form these
  are the first fields, and the window opens with them. An entry with a `menu` opens another menu. A
  command in the menu of another one has no button of its own.

`"edit": {"command": "PLATEEDIT", "tag": "PLATE"}` names the command that a double-click on a block
starts, for blocks with an attribute of that tag. The first `ask.object` or `ask.point` of the command
gets the point of the double-click. Without it the double-click opens the block's attributes.

`api` is the lowest version of the Module API it needs. `capabilities` lists what it does to the open
drawing, and can be empty:

| Capability | Lets it |
|---|---|
| `draw` | Add objects: `cad.place` |
| `read` | Look at the objects: `cad.current`, `ask.objects`, and `d:hatch_at`, which looks at the open drawing to find an area |
| `erase` | Take objects out: `cad.erase`. `cad.set_dimension` and `cad.set_reference` need `draw` too, as they put an object in the place of another |

A call that is not declared stops the command with an error. The Modules window and
`musacad --module list` show what each module declares.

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
it, use `musacad --module install <zip or folder>`, or Manage > Applications > Modules > Install from
File. Both say what the module does to a drawing.

## Asking

Each of these waits for the user. Esc ends the command. Enter alone gives the default, or `nil`.

| Function | Gives |
|---|---|
| `ask.point(prompt, {from = p, preview = drawing})` | A point with `x` and `y`. `from` draws a line to the cursor, `preview` moves a drawing with it |
| `ask.number(prompt, default)` | A number |
| `ask.text(prompt, default)` | A text |
| `ask.choice(prompt, {"Round", "Square"}, default)` | One of the choices |
| `ask.object(prompt, {"dimension"})` | The object of the open drawing under the pick box, of the kinds given or any kind; the point; and `cad.current()`. Without an object when nothing is there, and `nil` for Enter. The pick box is the one a click in the drawing has (PICKBOX): objects on locked layers, or off or frozen, are not there, a wide polyline is picked by its band, and a block reference by any line of it |
| `ask.objects(prompt, {"block"})` | Several objects of the open drawing, as a table, and `cad.current()`. Objects that were selected before the command start are given at once, the first time a command asks. Otherwise a click on an object takes it, and two corners take what a window (the second corner to the right of the first) or a crossing (to the left) catches; `W` and `C` choose which. Enter ends, and gives `nil` when nothing was taken. Only the kinds given, or any kind. Needs `read` |
| `ask.form(title, fields, draw)` | A window of fields; the values by their keys, or `nil` when cancelled |
| `ask.live_form(title, fields, draw)` | The same, with fields that depend on their values |

The kinds, for `ask.object`, `ask.objects` and `d:nearest`, are `point`, `line`, `circle`, `arc`, `ellipse`,
`polyline`, `text`, `dimension`, `block` (also written `insert`), `xline`, `ray`, `hatch` and `other`.

A form's field is `{key = "width", label = "Width", type = "number", default = 40}`. The type is
`text`, `number`, `choice` (with `choices = {...}`), `combo` or `check`. A `combo` is a list that can also be typed into: it
has `choices` for the user to pick from, and gives the choice or whatever text was typed, so a material can be
picked or written in one field. Its `default` is shown, also when it is not in the list (the first choice is not taken). In a script the fields are asked for
one by one at the command line, where a space ends an answer, so keep each choice to one word.

`draw(values)` can return a drawing, shown beside the fields while they change, and after it a text
shown under the drawing, such as a weight or a force. When the values make no sense, stop it with
`error("The hole is larger than the plate.", 0)`: the window shows the words, and OK waits for
better values.

In `ask.live_form` the fields are a function, `fields(values, key)`. It is called with an empty table
for the first fields, and again each time a field with `remakes = true` gets another value; `key` is
that field's. The `default` of each field it gives is what the window shows, so hand on the values to
keep:

```lua
local function fields(values)
    local shape = values.shape or "Round"
    return {
        {key = "shape", label = "Shape", type = "choice", choices = {"Round", "Square"}, default = shape, remakes = true},
        {key = "size", label = shape == "Round" and "Radius" or "Side", type = "number", default = values.size or 10},
    }
end
```

## Drawing

`cad.drawing()` makes a drawing in memory, and `cad.open("blocks/frame.musa")` opens one of the
module's own. `cad.place(d, at)` puts its objects into the open drawing with its 0, 0 at the point. They
go into the space that is open, as a drawn line does: the model, or the paper of the layout that is
open (or the model, when a viewport of the layout is active).

**A run is done as a whole or not at all.** What a command places, erases and changes is collected, and
goes into the drawing when its function returns, as one Undo. When the script fails, is stopped, or the
user presses Esc, the drawing stays as it was. `cad.current()` shows the drawing with what the same run
has placed and erased so far, so a command can look at its own work and go on from it; what it has
placed cannot be erased or changed again before the run ends, as it is not in the drawing yet.

A point is `{x, y}` or `{x = 1, y = 2}`. Angles are in radians, counter-clockwise.

| Function | |
|---|---|
| `d:point(p)`, `d:line(a, b)`, `d:circle(center, radius)` | |
| `d:arc(center, radius, from, to)` | |
| `d:polyline(points, {closed = true, bulges = {...}, width = 0.5})` | `widths = {{0, 2}, ...}` gives each segment its width at the start and at the end, for an arrow head |
| `d:ellipse(center, major, ratio, from, to)` | `major` is the long axis as a vector |
| `d:text(p, text, {height = 2.5, angle = 0, align = "left"})` | `align` is `left`, `center`, `right` or `middle`, as TEXT's Justify has them, or `tl`, `tc`, `tr`, `ml`, `mc`, `mr`, `bl`, `bc`, `br` for the top, middle and bottom. The point is then the one of the text's box |
| `d:xline(p, to)`, `d:ray(p, to)` | A construction line through `p`, or a ray from it. `to` is a second point, or an angle in radians |
| `d:linear_dimension(a, b, line, {text = "<> H7", tolerance = "symmetric", upper = 0.1, lower = 0})` | Also `d:aligned_dimension`. `line` is a point the dimension line goes through. `<>` in the text is the measurement. The tolerance is `none`, `symmetric`, `limits`, `basic`, `reference` or `deviation`; a text of its own shows instead of `symmetric`, `limits` and `deviation` |
| `d:radius_dimension(center, on_arc, text_at, opts)`, `d:diameter_dimension(center, on_arc, text_at, opts)` | A radius or a diameter dimension of an arc or a circle: its `center`, a point `on_arc` where the arrow goes, and `text_at`, where the text and its leader go (inside the circle, the text sits on the dimension line). `opts` are those of `d:linear_dimension`. `<>` in the text is the measurement, which has the R or the diameter sign already |
| `d:angular_dimension(vertex, a, b, arc_point, opts)` | The angle at `vertex` between the rays through `a` and `b`, with `opts` as above. `arc_point` is a point of the dimension arc: the angle it lies in is the one measured (so the same rays give 60 or 300 degrees), and its distance from the vertex is the radius of the arc. The measurement is in degrees |
| `d:ordinate_dimension(feature, to, {axis = "x", origin = {0, 0}, text = "<>", tolerance = "none"})` | An ordinate dimension: the x or y of the feature from `origin`, on a leader to `to`. When there is no `axis`, a leader that goes more up than across measures x, as DIMORDINATE chooses. The origin moves with the drawing when it is placed, so that the value stays the same |
| `d:hatch(objects, {pattern = "ANSI31", scale = 1, angle = 0})` | Inside closed objects, the outermost first. `SOLID` fills |
| `d:hatch_at(p, {pattern = "ANSI31", scale = 1, angle = 0, gap = 0})` | A hatch of the area round the point, found in the open drawing as HATCH's pick point finds it: the lines, arcs, polylines, circles and ellipses that can be seen in the open space, and those inside block references (nested ones too), with what is closed inside as islands. So a part drawn as a block, such as a screw, ends the area or leaves a hole in it, as in HATCH; to hatch across such parts, find the area in a drawing of the loose lines alone. `gap` joins ends that are that close. Gives nothing when no closed area is round the point. It is in the coordinates of the open drawing, so place the drawing at 0, 0. Needs `read` |
| `d:area_at(p, {gap = 0})` | What HATCH would find round the point in this drawing (`cad.current()` is the open one), without drawing anything, so the lines inside block references count as they do for `d:hatch_at`: a table with `area` (the outer loop less the islands), `perimeter` (the length of all the loops) and `loops`, lists of points, the outer one first. Arcs are chords at most 0.00001 from the curve. Gives nothing when no closed area is round the point. Needs `read` |
| `d:add_layer(name, 0xFF0000)`, `d:set_layer(name)` | A layer, with a colour, or with a table of what it has: `d:add_layer("NOTES", {color = 0x808080, linetype = "Dashed", lineweight = 0.18, plot = false, description = "Not plotted"})`. `linetype` is `Continuous`, `Dashed`, `Center` or `Hidden`, `lineweight` is in mm and `plot = false` is No plot. A layer that is not given something is white, continuous, 0.25 mm and plotted. When the drawing has a layer of that name already when the drawing is placed, the drawing's own layer stays as it is |
| `d:attribute(p, tag, value, {height = 2.5, prompt = "...", hidden = false, align = "left"})` | For a block. `align` is `left`, `center`, `right` or `middle` |
| `d:block(name, objects, base)` | The objects become the block |
| `d:insert(name, p, {scale = 1, angle = 0, mirrored = false, attributes = {TAG = "value"}})` | `mirrored` turns it over its own x axis, before the angle |
| `d:join(objects)`, `d:group(name, objects)`, `d:objects()` | |

Each drawing function gives an object. It has `layer`, `color`, `linetype` and `lineweight` (in mm,
or `"ByLayer"`) to read and set, `text`, `length` and `type` to read, `geometry`, a table of what it is
made of (below), and `bounds()`, `move(dx, dy)`, `rotate(angle, about)`,
`scale(factor, about)`, `reverse()`, `copy(dx, dy)`, `offset(distance)`, `delete()` and
`attribute(tag, value)`. A block reference also has `position`, `angle`, `scale_factor`, `mirrored`,
`block`, the name of its block, and `attributes()`, a table of all its values by tag.

`geometry` has `kind`: `point`, `line`, `circle`, `arc`, `ellipse`, `polyline`, `text`, `dimension`,
`block`, `xline`, `ray`, `hatch` or `other`, and what that kind has: `a` and `b` for a line; `center` and `radius`,
and `from` and `to` for an arc; `points`, `bulges` and `closed` for a polyline; `position`, `height`,
`angle` and `align` for a text; `base`, `direction` (a unit vector) and `angle` for a construction line
or a ray; for a dimension its `type`, `a`, `b`, `line`, `measurement`, `text`, `prefix`, `suffix`,
`tolerance`, `upper` and `lower`. In a radius or a diameter dimension `a` is the centre, and it has `center` and `radius` (of the arc). In an angular dimension `a` is the vertex, `b` is on its first ray and `line` on its second (the dimension runs counter-clockwise from the first to the second), and it has `vertex` and `arc_radius`. The `measurement` of an angular dimension is in degrees. In an ordinate dimension `a` is the feature and `b` the end of the
leader, and it has `axis` (`x` or `y`) and `origin` too. A construction line has no `bounds()`. A hatch is `hatch` (a wipeout is `other`), and has `pattern`, `scale`, `angle` and `loops`: its boundary, a list of loops that are lists of points, the outer loop first and then the islands. Its arcs are chords as the hatch keeps them.

A block reference has `contents()` too, to read what it holds: a list of objects, each with `layer`,
`color` (0xRRGGBB), `linetype`, `lineweight` (in mm), `block` (the name of the block it is in) and `geometry`,
which is made as above and is in the coordinates of the drawing: the reference's place, size, angle and mirror
are applied. `layer`, `color`, `linetype` and `lineweight` are what the reference shows: an object on layer 0
or ByBlock takes the reference's. Blocks inside it are opened, so a part list can be made from the lines
and circles. An attribute is a `text` with its `tag`, its value as `text` and `hidden`; a hatch is `hatch` with
its `loops`, `pattern`, `scale` and `angle`. A circle or an arc under a scale that differs along x and y is a
`polyline` through its points. Clipping of a nested reference (XCLIP) is not applied. A reference gives at most 20,000
objects. The list is a copy: it cannot change the drawing.

`cad.can_draw(text)` is true when every character of the text has a glyph in the font of the current text style (the stroke font's, or the TrueType font's; without a font engine, as in `--script`, a TrueType style counts as having every glyph), and needs `read`. `cad.text_width(text, height)` is the length of a text, `cad.today()` today's date as `2026-12-31`,
and `cad.echo(text)` and `print` write a line in the command line.

A drawing keeps one block of each name. When a block of the same name is there already, the one in
the drawing stays, so give blocks that differ different names.

## Reading the open drawing

`cad.current()` gives a copy of the open drawing as it is now. It has all the reading functions
above, and:

| Function | Gives |
|---|---|
| `d:references("BALLOON_*")` | The references to a block, or to all whose names begin so |
| `d:block_counts(space, {nested = true})` | How many references there are to each block, by its name: `{BOLT = 8}`. In the space named (`nil` for the whole drawing). The items of an array are counted, and a dynamic block under its own name. Blocks inside other blocks are not counted, unless `nested = true`: then the references inside each block count too, once for every reference to it that is counted, and so through every level. A plate with four units of two bolts each, placed twice, gives `PLATE = 2, UNIT = 8, BOLT = 16`. That is what a parts list needs, and what the Include nested blocks option of Data Extraction does |
| `d:layers()` | The layers, in the order of the drawing's list, each a table with `name`, `color` (0xRRGGBB), `linetype`, `lineweight` (in mm), `on`, `frozen`, `locked`, `plot`, `description` and `current`. To read only: a module cannot turn a layer of the open drawing off, freeze it or lock it |
| `d:space()` | The open space: `Model` or the layout's name. Each object has its `space` too |
| `d:nearest(p, {"line", "circle"}, reach)` | The object nearest to a point in the open space, of the kinds given or any kind, and how far it is. With a `reach`, only one within it, picked as the pick box picks (see `ask.object`) |
| `d:objects(space)` | The objects, or only those of one space: its name, or `true` for the one that is open |
| `d:units()` | How the drawing measures: `insunits` and `unit` (INSUNITS: 4 and `Millimeters`), `lunits` and `luprec` (LUNITS and LUPREC), `aunits` and `auprec`, and `metric` |
| `d:dimension_style()` | What the current dimension style gives a new dimension: `name`, `text_height` (DIMTXT), `arrow_size` (DIMASZ), `precision` (DIMDEC) and `scale`. Musa CAD has no DIMSCALE on top of those sizes (a DXF file's DIMSCALE is multiplied into them when it is opened), so `scale` is always 1. `annotation_scale` is the name of the annotation scale (CANNOSCALE) and `annotation_factor` the drawing units for one unit on paper |
| `d:annotation()` | Where the drawing is drawn, to size annotation for the sheet: `mode` is `model`, `paper` (the sheet of a layout) or `viewport` (the model, through a viewport of a layout that is active); `layout` is the layout's name (not in the model); `viewport_scale` is the active viewport's scale in paper millimetres for one drawing unit (only through a viewport); and `factor` is the drawing units for one millimetre on the sheet. See below |
| `cad.erase(objects)` | Nothing. Takes objects of `cad.current()` out of the drawing |
| `cad.set_dimension(e, {text = "<> H7", tolerance = "deviation", upper = 0.021, lower = 0})` | Nothing. Gives a dimension of `cad.current()` another text or tolerance; what is not given stays. Needs `draw` and `erase` |
| `cad.set_reference(e, {position = p, angle = 0, scale = 1, mirrored = false, block = "NAME", attributes = {TAG = "value"}})` | Nothing. Gives a block reference of `cad.current()` another place, size, block or attribute values; what is not given stays. A value that the new block has the tag of, and the old one too, stays unless it is given. The block can be one that the same run places. Needs `draw` and `erase` |

```lua
local d = cad.current()
for _, r in ipairs(d:references("BALLOON_*")) do
    print(r:attributes().ITEM, r.position.x, r.position.y)
end
```

The copy itself cannot be changed. To change an object, erase it and place another, or use
`cad.set_dimension` or `cad.set_reference`. The reference is changed in place: it keeps its layer and
properties, its space, its place in the draw order and its groups, and the user sees one object that
moved, and one Undo. As with every edit in Musa CAD (a MOVE too), the object has another number inside
the program afterwards, so read it again from `cad.current()` and do not keep the old one. The program
has no numbers that stay with an object.

Keep what a module needs to know later in block attributes, and list the tags in its documentation.
A drawing then never needs the module that made it, and other programs can read the values.

### Sizing annotation for the sheet

A balloon, a text or an arrow has a size on the sheet, such as 2.5 mm, and the drawing needs it in
drawing units. `d:annotation().factor` is what to multiply a size on the sheet by:

```lua
local a = cad.current():annotation()
local height = 2.5 * a.factor      -- the height of a text that is 2.5 mm tall on the sheet
local radius = 4 * a.factor        -- a balloon of 4 mm
```

- On the **paper** of a layout, `factor` is 1: what is drawn is in millimetres on the sheet already.
- **Through a viewport** (the user did MSPACE), `factor` is 1 divided by the viewport's scale. A viewport at
  1:50 shows 0.02 mm of sheet for one drawing unit of millimetres, so `viewport_scale` is 0.02 and `factor` is 50.
  What the module draws is put into the model, so this is what makes it the right size on the sheet. The
  scale is the one the viewport has when the command runs: it is not the annotation scale (CANNOSCALE), which a
  viewport does not change, and `d:dimension_style().annotation_factor` stays what CANNOSCALE says.
- In the **model**, `factor` is what the annotation scale gives (CANNOSCALE), as `annotation_factor` does. Use it
  when the drawing will be plotted at that scale.

The sizes of the dimension style (`text_height`, `arrow_size`) are in drawing units already and are not multiplied by `factor`.
Which viewport is active is the user's choice: when the command runs on the paper (`mode` is `paper`) and the
sheet has viewports, the module can say so and ask the user to enter one with MSPACE.

## What a module cannot do

- Read or write files, use the network, or start programs. `require` finds only the module's own
  scripts.
- Place a drawing that names other files, such as an external reference or a linked image. Bind or
  embed them first.
- Take the name of a command that Musa CAD has.
- Run for more than 5 seconds without asking the user something, or use more than 256 MB.
- Follow what the user does: be told when an object is moved, stretched or erased, and then change
  others. A module sees the drawing only while one of its commands runs, so a command such as a wall
  update has to be run again after. That would need the program to call a script while the user edits,
  with the objects that changed and a limit on what it may do while it runs.
- Add a new kind of object. Use a block with attributes: the drawing then opens, plots and exports to
  DXF on a computer without the module.

## How far that protects you

These limits keep a module away from your computer: it cannot reach your files, your other programs
or the network. They do not judge what it does to a drawing. A module that declares `erase` can erase
anything in the open drawing, and nothing checks who made a module that you install from a file.
Install those from people you trust, look at what it declares, and keep a copy of important drawings. One Undo takes back
what a command did.

- **Flatpak** keeps Musa CAD away from the rest of the computer. It does not keep a module away from
  the drawing that is open.
- **Python scripts that use [the library](C-API.md) are not limited at all.** They run outside Musa
  CAD, as ordinary programs with all the rights of the user who starts them.

## The modules MusaCAD publishes

Manage > Applications > Modules > Available lists the modules that MusaCAD publishes, and installs
them. The list is in [MusaCAD/modules](https://github.com/MusaCAD/modules). It is signed, and has the
SHA-256 of each module, so Musa CAD installs a module only when it is the one that was published and
does what the list says. Musa CAD reads the list when you open that tab, and at no other time.

**Modules by others are not in the list, on purpose.** A listing says that a module can be trusted,
and nobody could keep that promise for them yet. They can be shared as a zip and installed from the
file. Before the list takes the first one, all of this has to be there:

- **Signing.** Each author has a key of their own, tied to their modules, and there is a way to take
  back a key or a version.
- **Review.** Somebody reads the source of each version before it is listed, by rules that are
  written down, and has the time to keep doing it.
- **Capabilities that are enforced, not only declared.** This is so for `draw`, `read` and `erase`. It
  has to hold for every capability added later, before a listed module can ask for it.
