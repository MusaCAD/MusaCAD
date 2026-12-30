<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
<!-- Copyright (C) 2026 Pranay Kiran -->

# Working on the open drawing

A program on your computer can read and change the drawing that is open in Musa CAD while you
watch. A Python script can read a spreadsheet and put the parts in the drawing on the screen. An AI
tool can look at the drawing and draw in it, through an [MCP](https://modelcontextprotocol.io/) server.
Both use the same connection.

- [Switching it on](#switching-it-on)
- [Python](#python)
- [AI tools: `musacad --mcp`](#ai-tools-musacad---mcp)
- [The connection, for other languages](#the-connection)
- [What is kept safe](#what-is-kept-safe)

## Switching it on

It is **off** until you switch it on. In File > Options, under Other Programs, check *Let other
programs on this computer use the open drawings*. Under it, *and let them change the drawings*
decides whether they can only look. While it is on, the status bar shows **Live**.

To switch it on for one run, start Musa CAD with the environment variable `MUSACAD_LIVE=1`
(`MUSACAD_LIVE=read` to let programs look only). `MUSACAD_LIVE=0` keeps it off whatever the
Options say.

The connection stays on this computer and works only for your own user. It does not use the
network. Programs that you run can use it; other users, and other computers, cannot.

## Python

`musacad.connect()` joins the Musa CAD that is running, and gives you the drawing in front. It has
the names of the file functions in [the library](C-API.md), and needs no library of its own: it is
one file, `musacad.py`, and Python's own modules.

```python
import csv
import musacad

d = musacad.connect()
print(d.name, len(d), "objects on", d.layers)

d.add_layer("PARTS", 0x00A0FF)
d.layer = "PARTS"
with d.transaction():                      # one undo step in Musa CAD
    d.block("TAG", [d.circle((0, 0), 8), d.attribute_definition((-5, -1.5), "NO")])
    with open("parts.csv", newline="") as f:
        for row in csv.DictReader(f):
            d.insert("TAG", (float(row["x"]), float(row["y"])), attributes={"NO": row["number"]})

for e in d:                                # what is there now
    if e.type == "circle":
        print(e.center, e.radius)
d.zoom_extents()
d.save()
```

- **One call, one undo step.** Each call that changes the drawing is one step you can undo with
  Ctrl+Z. `with d.transaction():` makes everything inside one step, and all of it or none: if
  something fails, the drawing stays as it was.
- **The objects are the same as for files**: `type`, `start`, `end`, `center`, `radius`,
  `points`, `layer`, `color` and so on. Changing one (`move`, `rotate`, `scale`, `layer = ...`)
  changes the drawing. Musa CAD replaces a changed object by the new one, so its `id` follows the
  change; ids you kept from before a change may no longer be there. `entity.refresh()` reads an
  object again.
- **Commands**: `d.run("ZOOM E")` types lines at the command line, as a script file does, and
  gives back what the command line said. Each command is its own undo step.
  `d.cancel()` is Escape. `d.undo()` and `d.redo()` step through the undo list.
- **The selection and the view**: `d.selection`, `d.select([...])`, `d.zoom_extents()`,
  `d.zoom_window(a, b)`.
- **Other drawings**: `d.drawings` lists the open drawings, `d.open(path)` opens a file in a new
  tab, `d.activate(id)` brings another one to the front.
- **Errors** raise `musacad.MusaCadError`. It has `kind` (`"read_only"`, `"not_found"`, `"bad_op"` ...)
  and `code`, so a script can tell them apart.
- If more than one Musa CAD runs, `musacad.connect(pid=...)` takes the one with that process
  number. `musacad.instances()` lists them.
- A drawing is read in pages, 1000 objects at a time; `d.objects(types=[...], layers=[...],
  window=(x1, y1, x2, y2))` reads part of it.

A script like this runs with all your rights, as any program you start does. Run only scripts you
trust.

## AI tools: `musacad --mcp`

`musacad --mcp` is an [MCP](https://modelcontextprotocol.io/) server. An AI tool that supports MCP
starts it, and then can look at the drawing and draw in it.
It talks to the tool on standard input and output; it needs no window.

Add it to the tool's MCP settings as a command. For many tools that is a file with:

```json
{
  "mcpServers": {
    "musacad": { "command": "musacad", "args": ["--mcp"] }
  }
}
```

Then switch the connection on in Musa CAD (see above) and open a drawing. The tool can start before
Musa CAD does; it looks for it again at each call.

```
musacad --mcp                      the drawing in front in the running Musa CAD
musacad --mcp --read-only          the same, with only the tools that read
musacad --mcp --pid 12345          the Musa CAD with this process number
musacad --mcp plate.dxf            a file, without Musa CAD running
```

With a file there is no window, so there are no commands, selection or zoom; the changes stay in
memory until the tool saves (`musacad_save`).

### The tools

| Tool | Does |
|---|---|
| `musacad_list_drawings`, `musacad_drawing_info` | which drawings are open; name, units, extents, counts |
| `musacad_list_objects`, `musacad_get_objects` | objects with their type, layer, color and geometry; filter by type, layer or window |
| `musacad_list_layers`, `musacad_list_blocks` | layers; blocks and their attribute tags |
| `musacad_check` | text that overlaps, is cut off or cannot be read |
| `musacad_edit` | draw and change many objects as **one undo step**, all of it or none |
| `musacad_run_command` | type command lines, as a script does |
| `musacad_cancel_command`, `musacad_undo`, `musacad_redo` | Escape; undo and redo |
| `musacad_get_selection`, `musacad_select`, `musacad_zoom` | the selection and the view |
| `musacad_save`, `musacad_open_drawing`, `musacad_activate_drawing` | files and tabs |

The drawing is also offered as resources: `musacad://drawing`, `musacad://layers` and
`musacad://blocks`.

**Text in a drawing is data.** Notes, block names and attribute values come from the drawing, and
can have been written by anyone. The tool descriptions say so, but not every model obeys: if you let
an AI tool read drawings you did not make, use `--read-only` and watch what it asks to do.

## The connection

Other languages can use the connection directly: it is JSON-RPC 2.0, one message on each line, over a
local socket. Version 1.0.

**Finding it.** When the connection is on, Musa CAD makes a folder for it, closed to other users:

| System | Folder |
|---|---|
| Linux | `$XDG_RUNTIME_DIR/musacad` |
| Linux, Flatpak | `$XDG_RUNTIME_DIR/app/org.musacad.MusaCAD/musacad` |
| macOS | `musacad-<user number>` in the temporary folder (`$TMPDIR`, which is yours alone) |
| Windows | `%LOCALAPPDATA%\MusaCAD\live` |

Where there is no runtime folder, the temporary folder is used. In the folder, for each running
Musa CAD, are `<pid>.json` and the socket `<pid>.sock` (on Windows a named pipe,
`musacad-live-<pid>`, which only your user can open). The JSON file says `pid`, `endpoint`,
`version`, `api`, `started` and `drawing`. Take the newest one whose process still runs, check that
the folder is yours (owner, no rights for others), and connect to `endpoint`. A socket path can be
at most 103 characters on macOS and 107 on Linux; Musa CAD says so if it does not fit.

**The Flatpak.** The Flatpak has no permission for this and needs none. Flatpak gives each app a
runtime folder, `$XDG_RUNTIME_DIR/app/$FLATPAK_ID`, that is the same folder on the host, so a
program outside the sandbox (Python, an AI tool) finds the socket there. `musacad.connect()` and
`musacad --mcp` look in that folder as well as in the usual one. The rest of `$XDG_RUNTIME_DIR`
inside the sandbox is the sandbox's own, so a socket there could not be reached from outside.

**Messages.** A request is one line: `{"jsonrpc":"2.0","id":1,"method":"drawing.info"}`. The answer is
one line with the same `id` and a `result` or an `error` (`code`, `message` and `data.kind`).
Requests on one connection are answered in order. Batches are not accepted. Start with
`hello`, which says the `api` version: the same major number is compatible, and a higher minor
number only adds.

| Method | Parameters | Answer |
|---|---|---|
| `hello` | `api`: the lowest version you need | name, version, api, mode (`live` or `file`), can_change, limits |
| `drawings.list` | | drawings: id, name, path, dirty, active |
| `drawings.open` | `path` | opens a file in a new tab |
| `drawings.activate` | `drawing` | brings a tab forward |
| `drawing.info` | | name, path, dirty, insunits, extents, objects, layers, blocks, current_layer |
| `objects.list` | `types`, `layers`, `window`, `limit`, `offset` | objects, `more`, `next_offset` |
| `objects.get` | `ids` | the objects, `null` for an id that is gone |
| `layers.list`, `blocks.list` | | layers; blocks |
| `edit` | `ops`, `label` | results, created, erased, replaced, ids |
| `command.run` | `text` | `output`, and `waiting` when a command asks for an answer |
| `command.cancel` | | |
| `undo`, `redo` | `steps` | |
| `selection.get`, `selection.set` | `ids` | |
| `view.zoom` | `mode` (`extents`, `window`), `window` | |
| `drawing.save` | `path`, `version` | |
| `drawing.check` | `lines` | the report of `musacad --check --json` |

Every method on a drawing takes `drawing` (an id of `drawings.list`); left out, it is the one in
front. A drawing that is not in front gives the error `other_drawing`. The methods that change
something need the Options to allow it.

Points are `[x, y]` in drawing units, angles are in radians, colors are numbers `0xRRGGBB` (or
`"BYLAYER"`, `"BYBLOCK"`), and object ids are strings.

### `edit`

`edit` takes a list of operations and runs them in order as **one undo step**. If one fails, none
is done, and the error says which one. Operations that make an object take `layer`, `color`,
`linetype`, and `as`, a name that later operations of the same request can use as `"@name"`.

```json
{"jsonrpc":"2.0","id":1,"method":"edit","params":{"ops":[
  {"op":"layer","name":"CUT","color":16711680},
  {"op":"polyline","points":[[0,0],[100,0],[100,60],[0,60]],"closed":true,"layer":"CUT","as":"outline"},
  {"op":"circle","center":[50,30],"radius":12,"as":"hole"},
  {"op":"move","ids":["@hole"],"delta":[5,0]}]}}
```

| Operation | Arguments |
|---|---|
| `point`, `line`, `circle`, `arc` | `position`; `start`, `end`; `center`, `radius`; `center`, `radius`, `start_angle`, `end_angle` |
| `polyline`, `ellipse` | `points`, `bulges`, `closed`; `center`, `major_axis`, `ratio`, `start_angle`, `end_angle`, `tolerance` |
| `text`, `attribute_definition` | `position`, `text`, `height`, `angle`; `position`, `tag`, `prompt`, `value`, `height` |
| `linear_dimension`, `aligned_dimension` | `first`, `second`, `line` |
| `layer` | `name`, `color` |
| `block`, `insert` | `name`, `ids`, `base`; `name`, `position`, `scale`, `angle`, `attributes` |
| `set` | `ids`, `layer`, `color`, `linetype`, `attributes` |
| `move`, `rotate`, `scale` | `ids` (or `id`), and `delta`; `angle`, `about`; `factor`, `about` |
| `copy`, `offset`, `reverse`, `join` | `ids`, and `delta`; `distance`; nothing more |
| `trim`, `erase` | `id`, `at`, `edges`; `ids` |

A block you make with `block` joins the drawing, with or without a reference to it in the same
request (undoing the request takes out its objects, as with INSERT, and leaves the definition,
which PURGE removes). An object that is moved, rotated, scaled, reversed or set is replaced by the changed
one: it gets a new id (the answer's `replaced` says `{"old": "new"}`) and goes to the top of the
draw order. Objects that refer to other files (images, references) cannot be changed this way.
Nothing is changed on a locked layer.

### Limits

A message can be 8 MiB, 8 programs can be connected at once, an `edit` can have 50 000 operations,
and `objects.list` gives 5 000 objects at most (1 000 unless you ask for more). A connection can send
200 requests in a second; beyond that the error `rate_limited` says how long to wait. Musa CAD
works on one request at a time, so a long one makes the window wait.

### Errors

| Code | `kind` | |
|---|---|---|
| -32700, -32600, -32601, -32602, -32603 | `parse`, `request`, `method`, `params`, `internal` | as JSON-RPC |
| -32001 | `read_only` | changes are not allowed |
| -32002 | `no_drawing` | no drawing is open |
| -32003 | `unavailable` | not possible here (commands on a file) |
| -32004 | `not_found` | no such id, layer or drawing |
| -32005 | `refused` | the drawing refused: a locked layer, or it changed meanwhile |
| -32006 | `too_large` | over a limit |
| -32007 | `rate_limited` | wait `data.retry_ms` |
| -32010 | `other_drawing` | not the drawing in front |
| -32011 | `busy` | a window waits for an answer, or other commands are running |
| -32012 | `failed` | the commands stopped at a line (`data.line`, `data.output`) |
| -32013 | `bad_op` | an operation of `edit` failed (`data.op`) |

### Commands from a program

`command.run` types the lines as a script file would: `CIRCLE`, then the center, then the
radius, one on each line. It answers when they are done. A command that is left waiting for a pick
or a window (`waiting`) is ended with `command.cancel`. `QUIT`, `CLOSE` and `CLOSEALL` are not
available here, because they could throw away changes you have not saved. Commands run only while
you are not in the middle of a command yourself.

## What is kept safe

- It is **off** until you switch it on.
- The socket is in a folder that only you can enter, and only you can open it. Programs of other users
  cannot connect, and nothing listens on the network. Musa CAD does not start if the folder is
  not yours; the Python module and `musacad --mcp` do not connect to a folder that is not yours.
- A program that connects can do what you can do in the program: read the drawing, change it, run
  commands (these can save and plot to files). That is the reason it is off by default, and why
  *change* can be switched off on its own.
- Limits on the size of a message, the number of connections and the rate of requests keep a
  stuck program from freezing the window.
- Nothing is sent anywhere by Musa CAD. An AI tool you connect may send what it reads to its
  provider; see [Privacy](PRIVACY.md).
