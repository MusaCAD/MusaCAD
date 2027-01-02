<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
<!-- Copyright (C) 2026 Pranay Kiran -->

# Changelog

All notable changes to Musa CAD are recorded here. This project aims to follow
[Semantic Versioning](https://semver.org/).

## Unreleased

### Added
- Smart Plot. `SMARTPLOT` finds every sheet in a drawing by its title block frame and plots them
  all in one go, each on the paper and at the scale it was drawn for. Frames are found by their
  shape, by the name of the title block or by their layer, also when they are loose lines. The
  sheets are put in order and named by an attribute of the title block, such as the drawing
  number (#74).
- `PUBLISH` takes sheets from several drawings, with a preview, an order and names you choose. It
  plots to one PDF, a PDF for each sheet, or a printer (#74).
- Plotter Manager. `PLOTTERMANAGER` makes plotters with paper sizes of their own, such as a roll,
  and corrects a machine that plots a little long or short (#74).
- More paper sizes: ISO A5 and B1 to B3, ANSI C, D and E, ARCH A to E1 and US Legal.
- `musacad --plot --frames` and `--layouts` plot many sheets from the command line, and
  `-SMARTPLOT` does it from a script.
- The text of a plotted PDF can be searched, selected and copied, also from blocks, dimensions,
  tables and viewports. It looks the same as before.

- Modules. A module adds commands and ribbon buttons for one kind of work, such as mechanical
  drawings. The Modules window (`MODULES`) lists the ones MusaCAD publishes and installs them. It
  takes a zip file too, and so does `musacad --module`. Modules are written in Lua. Each says
  whether it adds, reads or erases objects in the drawing, and none can reach your files or the
  network. A command that fails or is stopped changes nothing. What modules draw is ordinary blocks
  and objects, so the drawing opens without the module too (#182). A module can pick objects, read
  what they are made of, draw hatches and dimensions with a text and tolerance of their own, and
  change a dimension's text. Its ribbon can have large and small buttons, menus and slide-outs. A
  form shows what the values give while you type, in a picture and in words, and a double-click on
  something a module drew can open its form again.
  What a module draws goes into the layout that is open, as a drawn line does. Modules can also
  draw construction lines, rays and ordinate dimensions, align text, hatch the area round a point,
  take several objects by a window, a crossing or the selection, change a block reference where it
  stands, read the drawing's units, dimension style and annotation scale, and see what their own
  command has placed.
- The Modules window shows each module as a card, with a picture, what it does to a drawing and its
  commands. An installed module says when a newer version is published, and updates with one click.
- Restart to Apply. After a module or the language is changed, an amber button in the header restarts
  Musa CAD and opens your saved drawings again. It asks about unsaved changes first.
- The Smooth constraint. `GCSMOOTH` (or `SMooth` in `GEOMCONSTRAINT`, or the button on the
  Parametric tab) joins a spline to another spline, a line, an arc or an open polyline: the ends
  meet, leave along one line and have the same curvature, and they stay so when either is edited
  (#70).
- Constraints and parameters are kept in DXF files, in the objects of Musa CAD's own. Other
  programs open the file and ignore them. AutoCAD's own constraints in a DXF file are not read
  (#70).
- The built-in text font draws superscript and subscript digits (N/mm², x⁻¹, H₂O), the Greek
  alphabet in capitals and small letters (Σ Δ Ω Φ α β γ δ ε θ λ μ π ρ σ τ φ ω and the rest), and
  the signs ÷ · − – √ ∞ ≈ ≠ ≤ ≥ ‰ and the arrows ← → ↑ ↓. Before, they were left out, so "N/mm²"
  plotted as "N/mm". They have the same size, stroke and width as the other letters, so text
  keeps its length.
- A character the built-in font has no glyph for is drawn as an open box, so it can no longer
  disappear from a drawing without notice. The box counts in the text's length, and `--check`
  still lists the character.
  They can also read the area, the perimeter and the loops of the region HATCH finds round a point,
  without drawing it, and the boundary loops of a hatch.
  A layer a module makes can have a linetype, a lineweight, No plot and a description.
  They can read the layers of the drawing, and whether each is on, frozen, locked or plotted.
  Block counts can include the blocks inside other blocks.
  A module can tell whether it draws in the model, on a sheet or through a viewport, and read the
  viewport's scale, to size its annotation for the sheet.
  They can draw radius, diameter and angular dimensions, read them, and change their text and
  tolerance.
  They can read what a block reference holds, placed as it places it, nested blocks, attributes and
  hatches included.
  They can ask whether a text can be drawn in the font of the current text style.
  A form can have a combo field: a list that can be typed into as well.
- Every object has a handle, a number of its own like AutoCAD's. It stays the same when the
  object is moved, changed or restored with undo, and when the drawing is saved and opened again,
  in `.musa` and in DXF (group 5). A copy, a pasted object and a part made by `EXPLODE` get new
  handles, and a handle is never used twice in a drawing, also after an object is erased. The
  objects in a block keep theirs too. Drawings from before open as usual and their objects get
  handles then; the next save writes them.

### Changed
- New ribbon icons. Every tool on a tab has a picture of its own, and the part that shows what it does
  is in colour. Many tools shared one gear before.
- Windows have clearer buttons, groups and tabs, and the button that Enter presses stands out. The
  Layer Properties Manager opens wider.
- `LIST` shows the object's handle (`Handle = 2A`), the same one that is saved with the drawing.
  Before, it showed a number that changed each time the drawing was opened.
- DXF files keep the handles of the objects. Before, they were made up when the file was written.
- Drawings saved by this version need this version or a newer one to open (file format 53).
- `PUBLISH` leaves out layouts with nothing on them, and does not go through the layouts on the
  screen any more.
- A PDF of a part of a drawing holds only that part. Before, the rest was in the file as well,
  cut off from view.

### Fixed
- Windows: `musacad.exe`, which some antivirus programs flagged and blocked the installer for, no
  longer edits PATH, and both programs show their name, publisher and version in Properties. The
  installer has the choice as **Add musacad to PATH**, ticked by default (#312).
- The empty drawing of a new start no longer counts as changed, so closing it does not ask to save
  it, and `MEASUREINIT` applies to it on every start.
- DXF and DWG files keep their layouts. Before, only the objects of one layout came in on a sheet,
  and every layout was saved as one, without its name. Now each layout keeps its name, its place
  among the tabs, its paper size and its objects, both ways.
- Block attributes that are centred or right-aligned stay in their place in DXF files, both ways.
  Before, they moved up or to the side.
- A layout made in inches, or with margins, comes in at its size and place on the sheet.
- `musacad --plot` leaves out layers that are set not to plot, as `PLOT` does.
- `LIST`, `MEASUREGEOM` and `LENGTHEN` give the angle between two lines and the included angle of
  an arc as they are, also when `UNITS` has another base angle or counts clockwise. Before, a right
  angle could read 270.
- A space can be typed in the value of an attribute (`INSERT`, `ATTEDIT`), the prompt and default
  value in `ATTDEF`, the description in `GROUP` and the text in `TABLEEDIT`. Before, a space ended
  the answer there.
- Plotting to a PDF that cannot be written over, such as one that is open in another program on
  Windows, says so. Before, the old file stayed and the plot was reported as done.
- The Plot window keeps a paper size it does not know, instead of changing it to A4.
- Musa CAD no longer crashes when the cursor passes a place where an object was erased or moved away.
  It could happen after a block with attributes was exploded and its parts were edited.
- Saving a layer state under a name that is already taken replaces it, instead of crashing Musa CAD
  (#252).
- ATTREDEF and BLOCK leave references of the block itself out of the new definition, and say so, instead of making a block that contains itself and hangs Musa CAD (#272).
- WBLOCK writes the attribute definitions of a block into the file, and adds `.musa` to a name that has no extension (#271).
- WBLOCK writes the linetypes and text styles of a block into the file. Before, a line with a loaded linetype came out continuous.
- The handle column that ATTOUT writes is the block reference's handle, written as AutoCAD does (`'2A`, an apostrophe and the handle in hexadecimal). It stays the same after ATTEDIT and when the drawing is opened again, so ATTOUT, edit and ATTIN can be done at different times (#273).
- A new reference of a block with visibility states shows its first state, and choosing the first state again hides what it should (#259).
- RESETBLOCK leaves an associative array with all its items, instead of reducing it to one object (#274).
- REFEDIT refuses an xref, as -BEDIT does, instead of editing a copy that the next XREF Reload replaces (#260).
- BPARAMETER Rotation takes a typed number as its radius (#261).
- A line held parallel or perpendicular to a line that is rotated now turns with it and keeps its length, also at 90 degrees (#254).
- MOVE says that an object fixed with GCFIX was not moved, instead of "Moved." (#255).
- ALIGN with one pair of points says that it moved the objects (#240).
- BREAKATPOINT at an end point says that a point at the end does not break the object, instead of "Split into 1 objects." (#239).
- OVERKILL's "combine parTial overlap" and "combine Endtoend" settings work on their own: turning off partial overlap no longer stops end-to-end joining (#242).
- DRAWORDER Above and Under say that the reference cannot be one of the objects being moved, instead of "No objects to move" (#243).
- EXTRIM lists only the objects it takes as cutting edges, and refuses a wrong pick at once (#269).
- CHPROP sets ByBlock for BYBLOCK and takes the nearest standard lineweight, and LIST shows BYBLOCK for a ByBlock colour, linetype and lineweight (#264).
- -LINETYPE Create refuses a pattern with something that is not a number, and says once that the linetype was loaded (#266).
- VPSCALE inside a viewport uses that viewport, and MVIEW ON, OFF, Scale, Center and Lock take a click inside the viewport, not only on its frame (#270).
- -HATCH with a layer that does not exist makes the layer and says so, and HATCHEDIT takes gradient names, so a gradient can be changed to another (#278).
- The bevel that CHAMFER adds takes the colour, linetype and lineweight of the lines, instead of coming out ByLayer (#245).
- `CLOSEALL` in a script asks about every drawing with changes, not only the one in front. Before, the others were closed without asking and their changes were lost (#258).
- `U` takes back layer changes (`LAYOFF`, `LAYFRZ`, `LAYISO`, `LAYMCUR`, `-LAYER` and the others), and `RENAME` and `PURGE`, each as one step. Before, it skipped them and undid the drawing change before them (#253, #217).
- `U` takes back what `AUDIT` fixed, as one step (#257).
- In `SELECT`, after `Remove`, `ALL` and `Previous` take objects out of the selection instead of adding them (#267).
- `-GROUP` Selectable says whether the group is selectable now, and `Yes` changes that. `No` or Enter leaves it as it is (#268).
- With `PICKADD` at 2 (the default), a click adds to the selection, as it does at 1. Before, it replaced the selection (#212).
- `PICKDRAG 0` no longer draws a box when you press and drag: a box takes two clicks. Picking one object of a group says how many objects it selected (#231).
- `PICKSTYLE`, `SELECTSIMILARMODE` and `DIMASSOC` are kept between sessions, as the other selection settings are (#228).
- `SETVAR` knows `POLARMODE`, `POLARDIST`, `POLARADDANG`, `SNAPTYPE`, `CANNOSCALE` and `WSCURRENT`, and lists them with `SETVAR ?` (#229).
- Settings no longer take values that do nothing: `GRIPS 2`, `PICKAUTO 2` and `3`, `SELECTIONCYCLING` other than 0 and 2, `PICKSTYLE 2` and `3`, `SELECTSIMILARMODE` with bit 32, `DIMALTU 6` and `POLARMODE 8` to `15` are refused, with the range that works (#232).
- In a script run with `musacad --script`, `OSMODE`, `SETVAR` and the other variables print their value, so a script can read it (#236).
- `OFFSETDIST` and `CMLSCALE` say a number is needed when you type a word, instead of "Requires a value of 0 or more." (#246).
- `MEASUREMENT 0` sets `CMLSCALE` to 1, and `MEASUREMENT 1` sets it back to 20, while it still has the other one's default (#247).
- `CELWEIGHT ?` lists the lineweights in hundredths of a millimetre (25, 50 ...), the numbers `CELWEIGHT` takes (#251).
- In a script, `SAVEAS` to a `.dxf` name writes a DXF file, and a `.dwg` name is refused. `OPEN` opens `.dwg` files (#218).
- In a script run with `musacad --script`, `SPELL`, `DATALINK`, `ALIASEDIT`, `CUI`, `TOOLPALETTES` and `TOOLPALETTESCLOSE` stop the script at their own line and say they need a window. `REINIT` prints its message (#279).
- `STATUS` shows the model space limits and `TIME` the time to the next automatic save. The timer line in `TIME` lines up with the others (#281).
- Close the drawing is now Ctrl+F4. Ctrl+W was both that and the selection cycling toggle, and over the drawing area only the second worked (#283).
- A space can be typed in the text of a dimension (`<> TYP`, `2x <>`) at the command line, in the dynamic input and in a script, and in the expression of `CAL`. Before, a space ended the answer (#219, #280).
- `DIMBASELINE` and `DIMCONTINUE` put the new dimension on the current layer, or on the `DIMLAYER` layer, and not on the layer of the dimension they start from (#220).
- Dimension text no longer sits on top of its dimension line. With the text centred (`DIMTAD` 0) the line stops either side of it, and the arc of an angular dimension stops for it, or runs clear of it with `DIMTAD` 1 to 4 (#225).
- `DIMFRAC` works. The fraction of an architectural or fractional value is stacked over a bar (0) or with a slash (1), or kept as `1/2` (2) (#226).
- `DIMOVERRIDE` takes `DIMTAD` 2 to 4 (outside, JIS, below) and `DIMTMOVE`, and a dimension draws them as a style does (#227).
- The `-DIMSTYLE` Status list and the `DIMTFAC` prompt show `DIMTFAC` with its decimals (`0.5`, not `0`) and the whole name `DIMTXTDIRECTION`. `DIMLUNIT` takes 1 to 5, as its prompt says, and a DXF file with 6 reads as decimal (#233).
- `-DIMSTYLE` Save refuses the names that the Dimension Style Manager refuses, with the same message (#262).
- `SCALETEXT` scales multiline text too (#241).
- `LIST` on multiline text shows its insertion point, height, width, font and text (#276).
- `-STYLE notes` changes the text style `Notes` and does not make a second one with another case (#265).
- Wording of messages and command descriptions matches what happens: `Saved 1 object.`, `Opened 1 object.`, `Imported 1 object on 1 layer.`; `-UNITS` tells the smallest fraction (`1/16`) and not `precision 4`; `DIMASSOC` says its new value; `MLEADEREDIT` says when a leader is added or removed; `BSAVE` says `Block "X" saved.`; `PASTEBLOCK` says the clipboard is empty; `-PLOT` in a script says an unknown layout or page setup name at its own prompt; `-PARAMETERS` Delete says which parameter still uses the one you delete; and the descriptions of `PURGE`, `WIPEOUT`, `SELECTIONPREVIEW`, `DYNMODE`, `MSLTSCALE` and `-RENAME` are corrected (#235).
- `docs/COMMANDS.md` describes `AUTOCONSTRAIN`, `SNAP` Style Isometric, `HATCHEDIT` and table styles as they are in the program (#256).
- A plot of the extents no longer cuts off the line on the edge, and a text mask counts in the
  extents. Construction lines and rays plot too, cut at the edge of the plot (#263, #221).
- A `SOLID` whose corners go round its edge plots as the two triangles it draws, not as nothing (#223).
- With `FILLMODE 0` a `SOLID` shows its outline, a donut has no lines across its ring and the
  outline of a wide polyline has no overlaps at its corners (#248).
- `IMAGEFRAME 2` leaves image frames out of plots, as its prompt says. The prompt offers the
  current value and Enter keeps it (#249).
- An ellipse keeps its own linetype scale (`CELTSCALE`) when the drawing is saved, so its dashes
  follow it when it is opened or plotted (#250).
- `AREA` by points measures a clockwise arc right, also the tangent arc (#213).
- `MEASUREGEOM` Angle measures a circle (the picked point and a second one on it) and takes
  Enter for `<specify vertex>`, then the vertex and two points (#214).
- Typed polar points and `DIST` follow the base angle and direction set in `UNITS`. The angle
  from the XY plane is 0 (#215).
- Polar tracking keeps its last angle when the increment does not divide 360 (#230).
- The tolerance of `SKETCH` is used: a sketched spline leaves out points that lie closer to the
  curve than that (#234).
- The precision asked by `SPLINEDIT` when converting to a polyline sets how many segments it has (#238).
- The title row of a new table is one cell across all columns, as in the previews (#275).
- The tools behind the arrow in a ribbon panel's title open again with a click, and they show above
  the drawing. So do the tools of a panel that is folded into one button in a narrow window.
- Enter in the Search commands box starts a command once, not twice.
- In a script, a typed point on a construction line or a ray picks it, so OFFSET, ERASE and the
  other commands work on a drawing that holds only those (#222).
- RENAME refuses a name that another entry has in a different case, such as `b2` beside `B2`, and
  a name with a character other programs cannot read, such as `<` or `|` (#216).
- DIMORDINATE puts its text where AutoCAD does: centred on the leader just past its end,
  reading from the bottom or the right. On the left the text no longer runs back over the
  leader, and at the bottom it is turned +90° instead of reading downwards. The text point
  written to DXF is the middle of the text (#295).
- The answers of commands can be read with Dynamic Input on. Before, the command line was hidden
  and `DIST`, `AREA`, `ID`, `LIST`, `TIME`, `STATUS`, errors and messages of modules showed
  nowhere. Now the last lines show above the bottom edge of the drawing for a few seconds and
  fade (errors in red), and F2 opens the whole command history in a window. `CLIPROMPTLINES`
  sets how many lines show (3; 0 turns it off) and `CLIPROMPTTIME` how many seconds they stay (5).
- Very large objects no longer make Musa CAD slow. A circle of radius 20,000 or a line 100,000 long
  took seconds and gigabytes of memory to draw, because the index used for snaps and picks filed
  it under every small cell it covered; it now takes a moment.
- A circle or an arc through three points is right far from the origin. At x = 4,000,000 it came out
  about 0.001 off, in CIRCLE 3P, ARC and the arc of a polyline.
- With `MIRRTEXT` 1, `MIRROR` makes a text a true mirror image, as AutoCAD does. Before, it only turned the text round. A TEXT or an attribute definition now has its own Backward and Upside down settings (shown in Properties, kept in `.musa` and DXF files, and followed by drawing, plotting and selection). They combine with the text style's. MTEXT is never mirrored (#244).
- `MLEDIT` Merged Cross and Merged Tee differ from Open Cross and Open Tee for a style with three lines or more. Open Cross cuts every line of the first multiline and the outer lines of the second. Merged Cross cuts every line of both except the centre lines. Open Tee opens the second multiline's near outer line. Merged Tee also opens its other lines on the stem's side of the centre, and the stem's inner lines go on to the centre line. On a style of two lines they give the same picture, as before (#277).
- With `MIRRTEXT` 1, `MIRROR` makes a text a true mirror image, as AutoCAD does. Before, it only turned the text round. A TEXT or an attribute definition now has its own Backward and Upside down settings (shown in Properties, kept in `.musa` and DXF files, and followed by drawing, plotting and selection). They combine with the text style's. MTEXT is never mirrored (#244).
- `MLEDIT` Merged Cross and Merged Tee differ from Open Cross and Open Tee for a style with three lines or more. Open Cross cuts every line of the first multiline and the outer lines of the second. Merged Cross cuts every line of both except the centre lines. Open Tee opens the second multiline's near outer line. Merged Tee also opens its other lines on the stem's side of the centre, and the stem's inner lines go on to the centre line. On a style of two lines they give the same picture, as before (#277).
- A module that asks for an object and then opens its form no longer leaves the prompt (for
  example "Select the next dimension") on the canvas behind the form and after it.
- With Dynamic Input on, a long prompt wraps to a second or third line in the tip beside the
  cursor, so you can read all of it. Before, the end was cut off. Only a prompt that needs more
  than three lines moves its long option list to the Down-arrow menu. Near the bottom edge the
  tip goes above the cursor instead of over it.
- HATCH (pick an internal point) and BOUNDARY use the objects inside block references, nested
  ones too, as boundaries and islands, so a hatch no longer runs through screws, pins and other
  parts that are blocks. Text and attribute values in a block leave a box in the hatch, as text
  does in AutoCAD. Objects on a layer that is off or frozen are left out, in blocks and outside.
  A hatch is not associative with objects inside blocks, as in AutoCAD. A pick left of an island
  no longer says "Valid hatch boundary not found." (#300). Modules' `d:hatch_at` and `d:area_at` find
  their areas the same way, so the lines inside block references now end an area there too.

## 0.12.0 - 2026-12-27

**Happy New Year, a few days early!** 🎉 Thank you for drawing with Musa CAD, for every bug
report and every idea. This is the biggest release so far, and much of it is what you asked
for. May all your polylines close in 2027.

### Added
- Properties shows the measurements of what you select: length, width, perimeter and area of a
  rectangle, and the lengths, areas, angles and sizes of lines, arcs, circles, polylines,
  ellipses, splines, hatches and regions. A circle can be resized by its diameter,
  circumference or area. Several objects show their total length and total area.
- Save the drawing as a picture: **Image...** (PNG or JPEG) and **SVG...** in the Export
  panel, or `PNGOUT`, `JPGOUT` and `SVGOUT`. Choose the area, size, resolution and a white,
  dark or transparent background. SVG files are in millimeters, so a laser cutter or
  Inkscape opens them at the right size. `musacad --plot` writes these files too (#170).
- Script files. `SCRIPT` runs the commands in a `.scr` file, with `RESUME`, `RSCRIPT` and
  `DELAY` as in AutoCAD. A line that fails stops the script and is named. `-PLOT` plots to a
  file from a script, and `musacad --script` runs one without a window (#172).
- DXF export in the version you choose: R12, 2000, 2004, 2007, 2010, 2013 or 2018. The
  Export DXF window lists them and remembers your choice, and `musacad --convert` writes them
  from the command line. R12 is for CNC, laser and older programs that read nothing newer.
  What R12 has no object for is converted to lines, polylines, solids and text, and the
  result says what was converted (#171).
- Associative arrays. `ARRAY` makes one object whose rows, items and spacing can be changed
  later in Properties, with its grips or with `ARRAYEDIT`. The source objects are edited once
  for every item. `ARRAYASSOCIATIVITY` 0 makes separate copies as before (#51).
- `REGION`, `UNION`, `SUBTRACT` and `INTERSECT`. Regions are areas with holes that can be
  joined, cut out of each other and measured with `AREA` and `MASSPROP`. Lines and arcs stay
  exact (#45).
- MTEXT editor: fractions, tolerances and fields are shown and edited in place, with buttons for
  **Stack**, **Field...** and **Paragraph** (alignment, bullets, numbers and indents). Indents,
  tabs and line spacing of AutoCAD's paragraphs are drawn. A text can have a background mask,
  and columns: a number of them, or as many as the text needs (#43).
- Annotation scaling. Annotative text, dimensions, leaders, tolerances, hatches and blocks have
  one size on paper: `CANNOSCALE`, or the scale on the status bar, sizes them in model space,
  and each layout viewport shows them for its own scale. Turn **Annotative** on in Properties,
  or in a text or dimension style for everything new (#76).
- Parametric constraints. Keep lines parallel, perpendicular, horizontal, vertical, collinear or
  equal, circles tangent or concentric, points together, objects symmetric or fixed, with
  `GEOMCONSTRAINT` or the Parametric tab. `AUTOCONSTRAIN` finds what holds already. Everything
  constrained follows when one object is changed (#70).
- Dimensions that drive the drawing: `DIMCONSTRAINT` gives a distance, radius, diameter or angle
  a value or an expression such as `width/2`. `PARAMETERS` lists the names and values, and a
  new value changes the drawing (#70).
- Changes of a single dimension, such as its text height or colors, are now kept in DXF.
- Plot style tables. `STYLESMANAGER` makes, edits and imports AutoCAD's `.ctb` files, which say
  how each color plots: in which color, how strong and how wide. Choose one in the Plot window
  or a page setup, or with `musacad --plot --plot-style` (#74).
- `DATAEXTRACTION` opens a window and lists more than blocks: count any objects by layer,
  color, linetype and other properties, with their lengths and areas added up. The choices can
  be saved to a file and loaded in another drawing (#71).
- Linetypes with shapes: `FENCELINE1`, `FENCELINE2`, `TRACKS`, `BATTING` and `ZIGZAG` are drawn
  as in AutoCAD, and are kept in DXF (#68).
- `UCS`: draw in a coordinate system of your own, moved and turned to fit a part that sits at
  an angle. Typed points, ORTHO, SNAP, the grid, rectangles, texts and dimensions follow it.
  Systems can be saved by name, and are kept in DXF (#173).
- Centre marks and centre lines follow the circle, arc or lines they belong to.
  `CENTERDISASSOCIATE`, `CENTERREASSOCIATE` and `CENTERRESET` change that (#45).
- A library for other programs: read, make, change and check `.musa` and DXF drawings from C,
  or any language that can call C, without a window or Qt. A Python module comes with it. See
  [the guide](docs/C-API.md) (#112).
- `ETRANSMIT` packs a drawing with its external references, images and data link files in
  one ZIP file or folder, ready to send. The paths in the copies are changed so everything
  opens from the new place. It lists missing files and the fonts used, and can bind the
  references, add a DXF copy or include the font files whose license allows it (#177).
- `XREF` **Bind** makes a reference part of the drawing, and **Path** points it at another
  file. Both can be undone (#174).
- Opening a drawing that another Musa CAD has open says who has it, and offers to open it
  read-only (#169).
- `COMPARE` shows what changed between two drawings: what only one of them has in green or
  red, what both have in gray, and a cloud around each change. `COMPARENEXT` and
  `COMPAREPREV` go through the changes (#178).
- `XREF`: **Overlay** attaches a drawing that is not passed on when this one is attached
  elsewhere, **Unload** keeps a reference without reading it, and the path can be full,
  relative or only the file name (#174).
- `XCLIP` shows only part of a block or an external reference, inside a rectangle, a polygon
  or a polyline. The boundary moves with the reference and is kept in DXF (#174).
- Layout viewports can have any shape. `MVIEW` **Polygonal** and **Object** make a round
  detail view or an L-shaped one, `VPCLIP` changes the boundary of a viewport, and `MVIEW`
  **Lock** keeps its scale (#175).
- Dynamic blocks. In the Block Editor, `BPARAMETER` adds a distance, point, angle, flip or
  visibility parameter, and `BACTION` says what it does: move, stretch, scale, array, rotate
  or flip. `BVSTATE`, `BVHIDE` and `BVSHOW` set up visibility states. Each reference then has
  grips and rows in Properties for its own values, and `RESETBLOCK` puts them back (#75).
- `SPELL` checks the spelling of the drawing's text, attributes, tables and dimensions. It
  uses the Hunspell dictionaries on your computer and remembers the words you add (#62).
- Fields of objects: a text can show the area, length, layer or another property of an
  object and follow it as it changes. **Formula** fields work out sums, with other fields in
  them (#62).
- **Vertical** in the Text Style window and `-STYLE` writes the letters one under another,
  and is kept in DXF (#62).
- Musa CAD in other languages, starting with Spanish. It follows the language of your system,
  or choose one in Options. Prompt options work in your language and, with an underscore, in
  English: `_Close`. The Spanish texts are new, so corrections are welcome. The
  [translation guide](translations/README.md) explains how to add a language (#179).
- About Musa CAD shows the build details with a **Copy** button for bug reports, the credits,
  the libraries and their licenses, the full license text and the privacy policy.
- Double-click a `.musa`, `.dxf` or `.dwg` file to open it in Musa CAD, on Linux, Windows and
  macOS. The drawing opens as a tab of the running window. The AppImage has **Add to
  Desktop** in Options, which sets this up. Files dropped on the window open too.
- `musacad` works in a terminal after installing. The Windows installer adds it to PATH (you
  can untick this), the AppImage adds it to `~/.local/bin` the first time you open it, and the
  macOS app offers to add it. For the Flatpak, Options has a line to copy and run once. Options
  can also remove the command.

### Changed
- The menu at the top left says **File** and has an arrow, and `Alt+F` opens it. It was only
  a logo before, which did not look like a menu.
- **Open** opens DXF and DWG files directly, several at once if you like. There is no need to
  use Import. Saving offers a `.musa` file beside the original, which stays as it is.
  DWG files need a converter, as before; Musa CAD helps you to set one up.

### Fixed
- Numbers in Properties keep their digits. Pressing Enter in a field such as Start X rounded a
  number like `1234567.89` to six digits and moved the object.
- The command line shows large coordinates in full, `12345, 200` and not `1.234e+04, 200`.
- `-LINETYPE` Load, `-DATAEXTRACTION`, `TABLEEXPORT`, `ATTOUT`, `ATTIN`, `DIMEX` and
  `DIMIM` work in scripts: the file name is asked at the prompt. They tried to open a window.
- A new drawing opened beside another one starts with its own insertion base point (`INSBASE`)
  and multileader styles. It took over the other drawing's before.
- An empty check box can be seen on the dark theme: its frame was darker than the window.
- `RECTANG` with a rotation puts the far corner at the point picked. The rectangle was turned
  away from it before.
- Plotting, printing, plot preview and pictures copied to the clipboard from the program's
  window include attached images. Only `musacad --plot` had them before.
- Dimensions in exported DXF files show in programs that do not draw them on their own. They
  were missing there, because the file did not have them as drawn (#171).
- Accented and other non-English letters in DXF files. Exported texts and layer names came out
  garbled in some programs, and older files in Western, Central European, Cyrillic, Greek,
  Turkish and Baltic code pages opened with wrong letters (#171).
- Attribute values of blocks inside other blocks, and of blocks in an attached drawing, are
  kept. They showed the defaults, or wrong text, after opening the drawing again.
- Data links with a relative path are found from the drawing's folder, not from the folder
  the program was started in (#177).
- Fields of the drawing's properties, such as Title and Author, are filled in by
  `musacad --plot` and `musacad --check` too.
- A whole ellipse in a DXF file whose end angle was rounded, such as `6.2832`, is drawn. It
  opened as a dot.
- A text style in a DXF file that names a font file, such as `roboto.ttf`, uses that font
  when it is installed. Only a few common names were found before.
- The diameter sign (`%%c`) in text with a font that has none, such as Arial, is drawn as
  `Ø`. It was an empty box.

## 0.11.0 - 2026-12-21

### Added
- Automatic save. Every `SAVETIME` minutes (10 by default, 0 turns it off; also in
  Options) Musa CAD keeps a copy of each drawing with unsaved changes. After a crash or a
  power cut, Drawing Recovery offers the copies at the next start. Each one opens in a new
  tab, and your own file changes only when you save it (#168).
- Drag a ribbon panel by its title to reorder it. An insertion mark shows its new
  position; Escape cancels. Dropping outside the ribbon floats the panel. Panel order
  is saved for the next session (#73).
- **More Commands...** in the Quick Access Toolbar lets you search and select additional
  commands. The tools and their visibility are saved in settings and named workspaces (#129).
- Commands and options accept AutoCAD's global `_` prefix. A leading `.` runs the
  built-in command even when a user alias replaces it. Combined forms such as
  `._LINE` work in command entry, macros, autocomplete and command repeat. Leading
  `.` and `_` are reserved for these prefixes in command aliases (#124).
- Page Setup Manager imports named setups from another `.musa` drawing. Select several
  setups at once and confirm before replacing matching names. Imported setups retain
  their paper, scale, orientation, offsets and plot style (#74).
- Custom tool palettes hold the commands you use most. Right-click a palette tab to create
  one, search for commands to add, and drag tools and tabs into order (#139).
- Named workspaces restore the ribbon too: tab and panel order, hidden and floating panels
  and the display mode. Drafting & Annotation restores the default ribbon (#134).
- MTEXT with degree, diameter or other symbols opens in the visual editor. **Source** shows
  its formatting codes, and you can switch back when the codes are supported (#146).
- Tables are exported to DXF with their borders and labels, as lines and text. The
  editable table and its data link stay in the `.musa` drawing (#154).
- The multiline Text Editor has a **Justify** list, Top Left to Bottom Right, for new and
  existing text.

### Changed
- New sessions start with the Endpoint, Midpoint, Center, Intersection, Perpendicular
  and Extension object snaps on (OSMODE 4263), so the common snaps work without
  opening Drafting Settings. Set OSMODE to 4133 for AutoCAD's smaller default set.
- New drawings use native format 51, which keeps line breaks in table cells. Earlier
  drawings still open; drawings saved in format 51 need this version or later (#152).

### Fixed
- Saving a drawing that another program or person changed since you opened it asks first:
  save under another name, overwrite it or cancel (#169).
- Quitting no longer goes ahead when a drawing you chose to save could not be saved, and
  no longer waits ten seconds after you discard a drawing's changes.
- A save or DXF export that fails, for example on a full disk, keeps the previous file.
  The new contents replace it only once they are completely written (#167).
- Saving or exporting to DXF reports an error when the disk fills up or the file cannot be
  finished, and the drawing stays marked as changed (#148).
- Exporting to DXF no longer marks unsaved changes in the native drawing as saved (#155).
- FIND and TCASE change only visible text and keep formatting and fields. They also find
  words split by formatting and inherited block attribute values (#141, #142, #143).
- Unicode escapes in stacked MTEXT are drawn (#144).
- CSV data links keep empty rows, quoted line breaks and spaces. A malformed file leaves
  the linked table unchanged (#149).
- Tables above 65,535 rows or columns are rejected with a message instead of being cut
  short. DATAEXTRACTION can still write the full result to CSV (#151).
- Line breaks in table cells appear on separate lines in the viewport, plots, EXPLODE
  and DXF (#156).
- Dragging a column in a table with more than 1,000 columns no longer changes a row (#158).
- Double-clicking near a table divider opens the cell that was clicked (#160).
- Extra tools of a floating ribbon panel open in its own window (#137), and closing Musa CAD
  with a floating panel no longer risks a crash (#135).
- Returning several floating ribbon panels keeps their order instead of reversing adjacent panels (#132).
- Command macros use FROM and M2P reference points correctly. A macro paused for a
  point waits while a point modifier or one-time object snap is being entered (#128).
- New, modified, deleted and imported page setups support Undo and Redo. Importing
  several setups is one undo step, and new changes clear the redo history (#123).
- Resetting a drawing clears its named page setups (#126). Invalid page setup records
  are rejected when opening or importing a native drawing.
- Recent Input in the drawing shortcut menu lists commands, including ribbon commands,
  without mixing in coordinates, values or text. Up/Down input recall keeps its full history (#121).
- `MULTIPLE CIRCLE` and other `MULTIPLE <command>` entries start the requested command
  directly. Nested MULTIPLE is rejected, and each completed repetition keeps its own undo step (#122).
- Space now accepts commands, confirms values and finishes prompts like Enter, with
  DYN on or off. At an empty command prompt, Space and Enter repeat the last command.
  Spaces in text and names, lasso mode switching and dialog controls keep their usual behavior (#117).
- Backspace in dynamic input removes complete Unicode characters without corrupting text (#118).
- PAN supports left-button dragging, hand cursors and a shortcut menu for exiting or
  changing the view. Zoom Previous restores the view from before PAN. In -PAN, Enter
  after the first point uses that point as the displacement (#72).
- Rectangular, polar and path arrays reject results above 100,000 objects, including
  all source objects and rows. Previews use the same limit. Rejected arrays preserve
  geometry, selection, undo/redo history and the drawing's saved state (#119).
- Array prompts reject out-of-range counts and allow invalid expressions to be corrected.
  Very small polar angles and path spacing no longer cause integer overflow or unbounded expansion (#119).
- Control codes in a dimension style's text prefix and suffix (DIMPOST, DIMAPOST)
  now show as symbols, so `%%p0.1` reads `±0.1` as it does in a dimension's own
  suffix (#164).
- MTEXT with a middle or bottom justification now sits on its point. Middle
  Center puts the text in the middle of its box, and bottom ones put the last
  line on the point, as in AutoCAD. Middle and bottom justified MTEXT and
  MLeader text in older drawings moves down slightly to its correct place.
- Changing the justification of existing MTEXT keeps its box in place and lines the text up
  inside it, so Middle Center goes to the middle of the box. Before, the text jumped around
  its old corner. This covers Properties, MATCHPROP and the Text Editor, and JUSTIFYTEXT
  now works on MTEXT too.
- A lineweight heavier than 0.25 mm set on text, or on its layer, now shows in the
  drawing when lineweights are displayed, as it already did in plots. Lighter
  text keeps its normal screen weight.
- Table rows grow to fit multiline cell text instead of letting it run over the rows
  around it. A taller row set with a grip keeps its height, and a merged cell grows
  only the last row it covers. Edits, data link updates and table style changes
  all fit the rows, and the result is the same on screen, in plots, EXPLODE and
  DXF (#162).

## 0.10.0 - 2026-11-29

### Added
- Test Block (`BTESTBLOCK`) opens a temporary reference from the current Block Editor
  contents. Close Test Block (`BCLOSETEST`) discards test edits and restores the editor,
  including unsaved geometry, selection and undo history. Both are available on the ribbon (#75).
- A floating multiline text editor opens after MTEXT's corners and when editing existing
  multiline text. Font, height, bold, italic, underline, overline, strikethrough, color and
  symbols apply to selected characters. Ctrl+Enter saves; Esc cancels. Unsupported
  formatting remains editable as source without removing its codes (#43).
- Zoom Object fits selected entities, or prompts for a selection. The ribbon and navigation
  bar include Zoom Object, Window and Previous (#72).

### Changed
- On Windows laptops with two GPUs, Musa CAD now runs on the dedicated GPU instead of the
  integrated one, the way games do, so the viewport is smoother. It also sets its own
  Windows graphics preference to High performance on first start (Settings > System >
  Display > Graphics); a choice you made there is kept.
- The Windows installer now ticks "Open .musa drawings with Musa CAD" by default, so
  double-clicking a drawing opens it. It was easy to skip before. You can still untick it.
- Available updates appear as a small icon beside command search. The tooltip names the
  new version; clicking opens update details. Current and skipped versions stay hidden.
- About, crash reports and plot diagnostics identify the source revision instead of a
  compiler timestamp, which reproducible Flatpak builds replace with a fixed date.

### Fixed
- Blocks with a nonzero base point now appear at the correct insertion point, including
  nested, rotated and scaled references. Picking, bounds and plots use the same transform.
- Switching between drawings or a block test refreshes the viewport even when both
  scenes have the same local revision number.
- Saving a block through BEDIT or REFEDIT keeps its insertion units. Closing drawings or
  quitting now waits for the Block Editor to close, so its save cannot be skipped.
- Release packaging reads the version from CMake and rejects a mismatched manual version
  or release tag. Linux and Windows workflows and the local AppImage/Flatpak scripts no
  longer default to 0.1.0.
- AppImage packaging finds the Wayland plugins supplied by the installed Qt version.
  Linux package builds use Ubuntu 24.04 and check drawing loads, PDF plots and block controls.
- Save dialogs start with the drawing's name and the right extension (`.musa`, `.dxf`,
  `.dwg`, `.pdf`). In the Flatpak the dialog saves exactly the name typed, so a drawing could
  end up without `.musa` and then not open from the file manager (#109). Open Drawing also
  offers "All files", for drawings already saved without the extension.
- The viewport no longer redraws 60 times a second while nothing changes. At rest it now
  uses almost no CPU, and it goes back to full speed as soon as you move the mouse, type or
  the drawing changes (#110).
- Closing the window always ends the program: it quits even if another of its windows is
  still open, and if shutting down ever hangs, the process exits anyway after 15
  seconds instead of staying in the background (#111).
- Zoom All includes the drawing limits and visible geometry. Ribbon Extents preserves
  view history, and window/center zoom calculations use device pixels on HiDPI displays (#72).
- Bold and italic TrueType flags in multiline text select the corresponding font faces (#43).
- Rotated linear dimensions imported from DXF use the default horizontal angle when
  group 50 is absent, preserving the correct measurement (#99).
- Dimension text with line breaks or literal backslashes survives saving and reopening,
  including prefixes, suffixes and inspection labels/rates (#100). Native format v50
  stores these strings with escapes. Older drawings still open; newly saved drawings
  require a version of Musa CAD that supports format v50.

## 0.9.0 - 2026-11-13

### Added
- **Hatches inside blocks** -- fills and patterns in a block definition are drawn wherever
  the block is inserted, turned and scaled with it, and FILLMODE applies. A DWG or DXF brings
  them in (445 of them in one production drawing), SOLID inside a block is filled, and
  BLOCK, EXPLODE, REFEDIT, WBLOCK and copying between drawings carry them. Saved in the
  drawing (format v46) and in DXF.
- **Dimension association in DXF** (#59). A DXF saved from Musa CAD names, for each
  associative dimension, the objects its points are on -- a line's end or middle, a
  polyline's vertex, a circle's or arc's centre -- as AutoCAD's DIMASSOC objects do, so the
  dimensions stay associative in AutoCAD and when the file is opened again. Opening an AutoCAD
  drawing, the dimensions it has associated follow their objects and the others do not, as
  there.
- **Multileaders with blocks** (#61). MLEADER's Content type Block -- `Enter block name or [?]
  <_TagCircle>:` -- puts a block at the end of the landing instead of text, and asks its
  attribute values (`Enter tag number <TAGNUMBER>:`). AutoCAD's standard ones (_TagCircle,
  _TagBox, _TagHexagon, _TagSlot, _TagTriangle, _DetailCallout) are added to the drawing the
  first time they are used; any block of the drawing works too. A multileader style can be of
  type Block, its source block what MLEADER uses (the Multileader Style Manager). Balloons are
  kept in the drawing (format v47); in DXF each goes out as its leader and a block reference
  with its values, and AutoCAD's come in. EXPLODE makes block references of them.
- **MLEADERCOLLECT** (MLC, Annotate > Leaders > Collect, #61): the selected balloons made one,
  their blocks in a row, a column or rows of a number you give, the first's leader to them.
- **ALIGNSPACE** (#77): two points of the model, picked through a layout viewport, and two
  points of the sheet -- the viewport panned and scaled so they fall on them.
- **RTEXT** (#77): text that shows a file's contents -- read again when the file changes --
  or the value of a DIESEL expression (`$(getvar,dwgname)`, `$(edtime,...)`, `$(+,...)` ...),
  as a multiline text with a field. `%<\AcDiesel ...>%`, AutoCAD's DIESEL field, now works in
  any text.
- **SUPERHATCH** (#77): an area filled with copies of a block side by side -- the copies the
  boundary cuts cut there, as lines -- or of an image or block reference already in the
  drawing (an image's copies clipped to the boundary), or with a wipeout; one group.
- **ARCTEXT** (#77): text along an arc -- outside it reading clockwise or inside reading the
  other way, fitted to the arc or set from its start, end or middle, off it by an offset --
  each character a text turned to the arc, the characters a group.
- **SYSVDLG** (#77): the System Variables window -- every system variable with its value,
  filtered by name; a value typed in is set as the variable's own command sets it.
- **LAYOUTMERGE** (#77): layouts made one -- each layout's objects onto the destination's
  sheet, where they were, and the layout deleted.
- **ARRAYPATH's Rows and Tangent direction** (#51). Rows repeat the items alongside the path,
  each row the path's offset by the distance between rows (to its left, or its right when
  negative); `Total` takes the distance from the first row to the last. Tangent direction
  takes two points on the selection, and that direction is laid along the path at the first
  item, every item turned with it; Normal leaves the selection as drawn. Before, Rows said a
  path array has one row, and the tangent vector was asked but not used.
- **Multilines inside blocks** (#45) -- BLOCK takes multilines in with the rest, and a block
  draws them wherever it is inserted, each line in its colour and linetype, filled and cut as
  the multiline is. EXPLODE (and REFEDIT) gives them back as multilines, a mirrored reference's
  turned over as MIRROR turns one; WBLOCK and copying between drawings carry them, and a
  multiline style used inside a block counts as in use. An AutoCAD drawing's come with it.
  Kept in the drawing (format v49) and in DXF.
- **Text in complex linetypes** (#68) -- a linetype's text elements, as acad.lin writes them
  (`["GAS",STANDARD,S=.1,U=0.0,X=-0.1,Y=-.05]`), are drawn along the line, scaled with the
  pattern and turned to read upright where the U option asks for it. Loaded from a .lin file
  or with an AutoCAD drawing, kept in the drawing (format v48) and in DXF. GAS_LINE and
  HOT_WATER_SUPPLY join the linetypes Musa CAD offers without a .lin file. Shapes in a
  linetype (from .shx files) are still left out.
- **Style galleries** (#78) -- the Dimension Style, Multileader Style and Table Style lists on
  Annotate show each style as a picture: a dimension with its arrows and text, a leader with
  its landing and content, a table's title, header and cells.
- **Extended tooltips** (#78) -- resting on a ribbon tool for a moment shows its command, the
  names it is typed as and what it does, as AutoCAD's do.
- **Floating ribbon panels** (#78) -- drag a panel's title off the ribbon and it floats in a
  window of its own, all its tools shown; Return Panels to Ribbon, or closing the window, puts
  it back where it was.
- **The nine gradient fills** (#41): besides the linear one, Cylinder, Inverted cylinder,
  Spherical, Inverted spherical, Hemispherical, Inverted hemispherical, Curved and Inverted
  curved, by the names AutoCAD's gallery gives them (GR_LINEAR, GR_CYLIN, GR_SPHER ...).
  HATCH's Gradient asks `Enter gradient pattern name or [?] <GR_LINEAR>:` first, and a
  gradient's name works at the pattern prompt too. They plot as they show, and go to and come
  from DXF as AutoCAD's gradients. Gradients are drawn in twice as many steps as before, with
  no hairlines between them in a PDF.
- **HATCH shows the area a pick would fill** (#41): at the pick prompt, when the cursor rests
  inside an area, its boundary is outlined, as AutoCAD previews it.
- **HATCHEDIT's Style, DRaw order, ASsociative and Transparency** (#41). Style
  `[Ignore/Outer/Normal]` leaves out the islands the style does not fill; DRaw order sends the
  hatch to the back or the front, or behind or in front of its boundary; ASsociative makes it
  follow its boundary again (or not); Transparency sets its own. recreate Boundary's
  `Associate hatch with new boundary?` now does what it says. ANnotative waits for annotation
  scaling (#76).
- **Hatch association in DXF** (#41): an associative hatch is written as one, each of its
  boundaries naming the objects it lies on, as AutoCAD writes them. Before, every hatch went
  out as not associative and came back that way.
- **Ctrl+1** opens and closes the Properties palette, as in AutoCAD.
- **CHAMMODE** and **OFFSETDIST** as system variables (CHAMFER's method; the distance OFFSET
  offers, negative for Through).
- **`musacad --dump-wiki-data <out.json>`** -- the facts the Musa CAD Wiki generates its
  reference pages from, read off the program itself: every command with its aliases,
  description, icon and what it says when it starts (the prompt, with the real defaults of a
  fresh install, or the window it opens); which commands are system variables; the ribbon,
  tab by tab, with the command each tool starts and the tools not built yet; the Quick
  Access Toolbar; every keyboard shortcut; the native format's version; the command line's
  help. Headless, with settings of its own, so nothing a user customised gets into it
  (`docs/CLI.md`).
- `CommandRegistry::aliases_of(name)`, and SETVAR's list of variables as
  `system_variable_names()` (`command/sysvars.hpp`), shared by SETVAR and the export.

### Changed
- **Redesigned Dynamic Input (DYN / F12)**: compact antialiased UI-font text replaces the
  yellow stroke digits. Length, Width, Angle, Radius and Diameter have explicit labels;
  the active live value is highlighted, typed constraints show a padlock, and angle
  readouts have a degree sign. Prompts and input values occupy separate rows, with
  Tab / Enter / options hints during drawing. Fields avoid one another and the prompt,
  and fields, prompts and command suggestions stay within the viewport at its edges.
  Tracking tooltips use the same readable type. No changes to the coordinate-entry grammar.
- ARRAYPATH's default base point is the end of the path curve, as its prompt says: the
  selection stays where it is as the first item and the copies keep its offset from the
  path; a base point of your own goes on the path with the selection (#90).
- A polar array goes round by one base point for the whole selection -- the one given
  (ARRAY's Base point, -ARRAY's Base), else the centre of the selection -- so items that are
  not rotated keep their arrangement (#90).
- ROTATE's typed angles go the way ANGDIR says (#90).
- Block names are compared without case, as AutoCAD compares them (#92).
- The selection and grip settings (PICKBOX, PICKADD, PICKDRAG ...) are kept between
  sessions (#92).
- The contextual tab for one selected block reference is called **Block Reference**; Block
  Editor is the tab shown while BEDIT is open (#86). The Hatch Editor tab's **Pick Points**
  adds areas to the selected hatch (HATCHEDIT Add boundaries) (#92).
- The [plot-spec] line of each plot goes to stderr, not the command line (#91).
- The keyboard shortcuts for the clipboard, the drawing tabs and closing a drawing are named,
  so CUI says what a key is used for when you try to take it ("Ctrl+W is used by Close the
  drawing").

### Fixed
- **Opening a DWG or DXF no longer draws lines to the origin** (#93). Radius and diameter
  dimensions were read from groups that only linear ones have, so each one took (0,0) as its
  centre and drew a line from the drawing to the origin -- 300 such lines in one production
  drawing, removable only one dimension at a time. Each dimension type is now read from its
  own groups: radius (centre and point on the arc), diameter (two opposite points),
  two-line angular (the vertex where the lines cross, and the sides the arc lies between)
  and three-point angular. DXF export writes them the same way, so AutoCAD reads Musa CAD's
  radial and angular dimensions correctly; files written by earlier versions keep their
  meaning.
- Dimensions from AutoCAD keep their text -- `<> (TYP)`, `%%C<>`, `AS PER PID`, a second
  line under the first -- their own text height, arrow size, decimals, colours and
  tolerances (the DSTYLE overrides), text the author moved, and DIMSCALE (#93).
- A leader with a bend keeps every vertex; MULTILEADER comes in with its line, landing and
  text; SOLID and TRACE are filled; MINSERT places its whole grid; arcs, circles, ellipses,
  polylines, hatches and block references drawn mirrored (a reversed extrusion) land where
  AutoCAD shows them. Inside a block, a dimension draws as the drawing has it, and a leader
  or multileader as its lines and text (#93).
- Opening a drawing no longer loads the blocks AutoCAD keeps for each dimension's drawn
  form (1,336 blocks down to 337 in one drawing) (#93).
- **DXF files from Musa CAD open in AutoCAD-family programs, and Export DWG works with the
  ODA File Converter** (#95). The files said they were AutoCAD 2000 but were laid out the
  older way, without the owners and subclass markers that version reads by, and the
  converter rejected every one. They now have AutoCAD 2000's structure throughout -- each
  table record, entity, block and object -- and every drawing tried went to DWG and back with
  each of its objects. Opening a DXF no longer adds two empty blocks, `*Model_Space` and
  `*Paper_Space`, to the drawing, and a dimension inside a block keeps its drawn form when a
  DXF Musa CAD wrote is opened again.
- The built-in font's zero has no slash. Beside a diameter sign it read as one: `1.00`
  next to `Ø67.85` looked like `1.ØØ`. It is now an oval narrower than the O, as in
  AutoCAD's txt and simplex and in ISO lettering (#94).
- A `Ø` typed into text, and AutoCAD's `\U+2205`, draw the diameter sign in the built-in
  font; they were left blank, so `Ø250 THRU` read `250 THRU` (#94).
- **Ctrl+Y** redoes on Linux too (it was Ctrl+Shift+Z only) (#85).
- **Musa CAD no longer crashes when it closes** (#87, #97). Closing the window read the
  Dynamic Input settings from freed memory -- on some systems a crash on every exit, and the
  "closed unexpectedly" report on the next start -- and, on Wayland, the viewport could still
  be drawing into the window's surface after closing had destroyed it. The viewport now stops
  drawing while its window is hidden (closing or minimized) and picks up again when it is
  shown.
- **Clicked points work with a decimal comma** (#96). Under a locale that writes 1,5 for
  1.5 (es_CO, de_DE, fr_FR ...), a point picked in the drawing reached the command as
  `51,19483418,44,51084184` -- four numbers -- so no pick was taken ("Malformed coordinate").
  Musa CAD now passes numbers between its own parts with a '.', whatever the locale; what
  you type is read as before.
- **Older graphics cards draw through the software renderer instead of crashing** (#98). A
  GPU with less than OpenGL 4.5 (an Intel HD Graphics 3000 has 3.3) gets no context for the
  viewport; Musa CAD 0.8.0 then crashed on the way out. It now starts again on the software
  renderer -- Mesa's llvmpipe on Linux, opengl32sw on Windows -- and says so on the command
  line; only if that cannot draw either does it explain what is needed and close.
- Prompt defaults that are what Enter does: FILLET and CHAMFER's Trim mode, POLYGON's
  Inscribed / Circumscribed, MLEADER's leader type, a dimension's Text, ARRAY's angles (360
  for a full circle), STRETCH's displacement (the last one); PLINE's Close works from the
  first segment, where it is offered; ARRAY's Levels take Total; ARC's Continue and Direction
  read Ctrl (#90).
- The dimensions made from an object and TEXTEDIT say what happened once, after the engine
  has checked; the reason a pick cannot be dimensioned names what that dimension takes;
  CIRCLE Ttr's radius in the drawing's units; LIST says center (#91).
- CHAMFER and BREAK keep a polyline's arc segments; CHAMFER's Angle method is exact at any
  corner, not only a square one; FILLET's arc between curves takes the objects' layer;
  ROTATE and SCALE copies go over the rest; STRETCH stretches what a lasso or crossing
  polygon catches and takes C and CP (#92).
- MATCHPROP no longer copies a dimension's overrides under Hatch; its settings window has
  Transparency and Polyline (#92).
- The ribbon's Zoom In / Zoom Out zoom by the current view; repeating HATCH with the hatch
  just made selected asks for points instead of failing; Plot Preview's Plot... keeps the
  settings previewed, and PLOT keeps an orientation that was chosen (#92).
- The Layer Properties Manager refuses a name in use and freezing the current layer (#92).
- FILLET and CHAMFER's Undo takes back each corner of the run; DIMCONTINUE's Undo no longer
  counts a pick that made nothing; MLEADER's "No limit" maximum points; PEDIT makes the
  polyline at the Yes; the Dimension Style Manager's Rename checks the characters; DIMZIN
  keeps its feet-and-inches bits; \P typed at MTEXT is a paragraph break (#92).

### Documentation
- docs/CLI.md is a short version of the wiki's command-line page, which now has the JSON
  report of `--check` as well; how the command line is built is in ARCHITECTURE.md (#88).
- docs/BUILD.md is a short version of the wiki's Building page (#88); COMMANDS.md,
  AUTOCAD_CONFIG.md and ROADMAP.md say what the program does now (#89).

## 0.8.0 - 2026-10-23

### Added
- **Draw order** (#55) -- every object has its place in the draw order: a new one over the
  rest, a copy over its source, an edit where it was. **DRAWORDER** (`DR`, Home > Modify >
  Draw Order) brings objects to the front, sends them to the back, or puts them above or under
  others; **TEXTTOFRONT** brings text, dimensions or leaders over everything and
  **HATCHTOBACK** sends the hatches under it. Fills, hatches, wipeouts and images hide what is
  under them and not what is over them, on screen and when plotted; TEXTMASK's mask goes just
  under its text. Kept in the drawing; a DXF's own order is its draw order.
- **The Layer Properties Manager's Plot Style column** (#69) -- Color_N, greyed: a drawing's
  plot styles are colour-dependent, so a layer plots as its colour does.
- **Transparency on single objects** (#68, #69) -- the Properties palette's Transparency
  (ByLayer, ByBlock or 0 to 90 percent) and **CETRANSPARENCY** for new objects; kept in the
  drawing and in DXF.
- **ByBlock** (#68) -- colour, linetype and lineweight ByBlock: an object in a block is drawn
  in the block reference's (outside one, white, Continuous and the default lineweight). In the
  Properties palette, CECOLOR, CELTYPE and CELWEIGHT; AutoCAD's ByBlock objects come in from
  DXF so and go out so.
- **Wipeouts as objects of their own** (#40) -- a wipeout is a Wipeout in the Properties
  palette, LIST, the selection cycling list and Quick Select (which has the type), not a hatch
  to HATCHEDIT, Select Similar or Match Properties; EXPLODE leaves the lines of its frame. DXF
  reads AutoCAD's WIPEOUT entities -- they were dropped before -- and writes wipeouts as
  WIPEOUTs, WIPEOUTFRAME with them, instead of a colour-7 solid hatch.
- **Splines keep their fit points** (#39) -- a spline drawn with SPLINE's Fit method keeps the
  points it passes through, its knots, tolerance and end tangents: its grips are on those
  points, and dragging one fits the spline through the new place. MOVE, ROTATE, SCALE, MIRROR,
  STRETCH and REVERSE take them along; editing its control vertices (SPLINEDIT) makes it a
  spline by control vertices, as in AutoCAD. Kept in the drawing and in DXF, where AutoCAD's
  splines bring their fit points with them.
- **HATCHEDIT's ADd boundaries, Remove boundaries and Origin** (#41) -- areas picked inside
  join the hatch; a boundary of the hatch picked is taken out; the pattern's origin set to a
  point, a corner of the boundary's extents or its centre. Each one undo step.
- **ATTSYNC** (#75) -- `Enter an option [?/Name/Select] <Select>:`, the block by a reference
  picked or by name (wild cards too), `ATTSYNC block X? [Yes/No] <Yes>:`: each reference gets
  its block's attributes as they are now, keeping its values. Insert > Block Definition >
  Synchronize.
- **Multileaders follow their style** (#61) -- a multileader keeps the multileader style it
  was drawn with; modifying the style in the Multileader Style Manager changes the arrowhead,
  text height, landing and leader type of the multileaders drawn with it, as one undo step.
  A style multileaders are drawn with is not deleted.
- **F4 and F6** (#65) -- 3D Object Snap (3DOSMODE) and Dynamic UCS (UCSDETECT) switch and are
  kept between runs; the mode keys say what they switched (`<Ortho on>`, `<Osnap off>` ...).
- **Spline-fit polylines** (#52) -- PEDIT's **Spline** makes the polyline a spline-fit one, as
  AutoCAD does: the quadratic or cubic B-spline (SPLINETYPE 5 or 6) on its vertices, drawn in
  SPLINESEGS pieces a segment, and the vertices kept as its frame. A Fit or Spline polyline
  shows its grips on the vertices placed; dragging one, the vertex editor's Insert, Move and
  Delete, Close, Open and Reverse work on them and fit the curve again; **Decurve** brings
  them back. The vertex editor's **Tangent** (an angle or a point) sets the direction a Fit
  leaves the vertex in. SPLINE's Object turns a spline-fit polyline into the same curve as a
  SPLINE. All of it is kept in the drawing and in DXF (a POLYLINE with its frame vertices,
  read from AutoCAD's spline-fit and curve-fit polylines too).
- **A view's boundary** (#72) -- the View Manager's New View has AutoCAD's Boundary: the
  display as it is, or Define window, a window picked in the drawing that the view is saved to
  show.
- **Multilines** (#45) -- **MLINE** (`ML`) as AutoCAD draws it: `Specify start point or
  [Justification/Scale/STyle]:`, the multiline at the cursor as it will be, Undo and Close;
  Top, Zero and Bottom justification, the scale and the style (CMLJUST, CMLSCALE, CMLSTYLE).
  **MLSTYLE**: the Multiline Style window -- the styles, their elements (offset, colour,
  linetype), caps (line, outer arc, inner arcs, angle), fill and joints. **MLEDIT** and
  **-MLEDIT**: closed, open and merged crosses and tees, the corner joint, vertices added and
  deleted, cuts and welds. A multiline is one object -- grips on its vertices, moved, copied,
  rotated, scaled, mirrored and stretched, listed and exploded -- kept in the drawing and in DXF
  (MLINE and MLINESTYLE both ways).
- **Excel's number formats in data links** (#71) -- a workbook's numbers come into the table as
  their cells show them in Excel: dates and times (`15-Mar-23`, `6:00 PM`, `[h]:mm:ss`),
  percentages, thousands separators and decimals, scientific notation, fractions, currency
  symbols and text, negative numbers in brackets or with their own sign, and General (`0.3`,
  not `0.30000000000000004`).
- **Grip dimensions** (#65) -- a hot grip's stretch shows the length change and the resulting
  length, measured from the line's other end, the polyline vertex before or, for a circle's or
  an arc's radius grip, the centre; a value typed there sets it, and Tab moves between them.
  **DYNDIVIS** (how many show: 0, 1 or 2 for all) and **DYNDIGRIP** (which: the resulting
  length, the length change, the absolute angle, the angle change, an arc's radius), kept
  between runs.
- **DIMREASSOCIATE point by point** (#59) -- after the selection, each dimension's points are
  asked in turn, as AutoCAD does: `Specify first extension line origin or [Select object]
  <next>:` (a line or an arc picked gives both), `Specify second extension line origin
  <next>:`, an angular dimension's vertex and endpoints, `Select arc or circle <next>:` for a
  radius or a diameter; Enter keeps a point. The dimension then follows the objects the new
  points are on.
- **A composite feature control frame** (#62) -- the Geometric Tolerance window has AutoCAD's
  second row (symbol, two tolerances, three datums), drawn as the frame's second line.
- **REVCLOUD Modify** (#40) -- redraw a stretch of a cloud, as AutoCAD does it: the vertex
  nearest where the cloud is picked starts the section replaced, the points clicked make the
  new stretch, and Enter brings it back at the vertex nearest the last one; on a closed cloud,
  pick the side to erase. The new stretch gets lobes of the arc length in force, facing out;
  Reverse direction turns every arc of the cloud the other way. On an open polyline, the part
  between the two vertices goes.
- **An attached image's size as AutoCAD gives it** -- one unit wide at scale 1, so the scale
  factor is the image's width; or, in a drawing with a unit (INSUNITS), its true size from the
  resolution the file records (PNG, JPEG, BMP, TIFF): a 300 dpi scan of an A4 sheet comes in at
  210 x 297 mm. It used to be one unit per pixel, thousands of units wide. -IMAGEATTACH says the
  `Base image size`, shows the image's frame at the cursor, then sizes it by the cursor's
  distance from the insertion point (AutoCAD's scale factor) and turns it with the cursor
  (`Specify rotation angle <0>:`).
- **Image grips** -- a grip on each corner, as AutoCAD has them: dragged, the image scales
  about the opposite corner and keeps its proportions.
- **Dynamic Input's pointer input** (#65) -- where a point is asked, the value at the cursor is
  the cursor's coordinates, and Tab keeps the X and goes on to Y; for a next point, how far
  it is from the point before, polar (`distance<angle`) or, with **DYNPIFORMAT** 1, Cartesian.
  A coordinate typed there is taken as AutoCAD takes it -- relative to the point before unless
  DYNPICOORDS is 1, `#` absolute. **DYNMODE** (1 pointer input, 2 dimensional input, 3 both,
  0 off, negative off until F12) and **DYNPROMPT** (the prompt shown at the cursor or not); the
  three are kept between runs.
- **GRIPHOVER** and **GRIPOBJLIMIT** (#54) -- the colour of a grip under the cursor (a grip
  grabbed keeps GRIPHOT's), and no grips when more objects than GRIPOBJLIMIT are selected
  (100; 0 for no limit), as AutoCAD has them.
- **The dimension style's View Direction and Scaling for height** (#58) -- the Text tab's View
  Direction (DIMTXTDIRECTION) reads the text right to left; the Tolerances tab's Scaling for
  height (DIMTFAC) draws a symmetrical tolerance, the deviations and the limits at their own
  height beside the value, the deviations one over the other. Both kept in the drawing and
  in DXF; DIMTFAC, DIMTXTDIRECTION and DIMJUST are variables too.
- **-INSERT's options and previews** -- the block is carried at the cursor;
  `Specify insertion point or [Scale/X/Y/Z/Rotate]:` (those given before the point are not
  asked after it); `Enter X scale factor, specify opposite corner, or [Corner/XYZ] <1>:` sizes
  the block by the corner as the cursor moves, **Corner** and **XYZ** as in AutoCAD; the
  rotation turns with the cursor.
- **MEASUREMENT and MEASUREINIT** (#81, #41, #68) -- as in AutoCAD, a drawing is imperial (0)
  or metric (1). A new hatch takes its standard pattern from acad.pat or, metric, acadiso.pat
  -- the same patterns 25.4 times as large -- and keeps it: what is already drawn does not
  change with MEASUREMENT, and editing a hatch's pattern, scale or angle reads it again as
  MEASUREMENT has it now. MEASUREINIT is what a new drawing starts with (metric, in
  millimetres, unless you set 0: imperial, in inches), kept between runs. Saved in the drawing (format v41) and as DXF's `$MEASUREMENT`,
  now read as well as written; a hatch from an AutoCAD drawing keeps its size, read from the
  pattern lines it carries. Standard patterns are now written to DXF with their pattern
  lines, as AutoCAD writes them.
- **A drawing's own Dashed, Center and Hidden** (#68) -- each drawing keeps its definitions
  of the three, as AutoCAD keeps a loaded linetype's. A new drawing has acad.lin's or, metric,
  acadiso.lin's (DASHED 12.7, -6.35); a drawing saved before keeps the sizes it was drawn
  with, and a DXF's DASHED, CENTER and HIDDEN are its own. -LINETYPE Load and the Linetype
  Manager's Load offer acad.lin's sizes or acadiso.lin's as MEASUREMENT says, with the ISO
  linetypes ACAD_ISO02W100 to ACAD_ISO15W100; loading DASHED, CENTER or HIDDEN asks
  `Linetype DASHED is already loaded.  Reload it? <Y>` and redefines it. `acad.lin` and
  `acadiso.lin` at the file prompt mean those sizes.
- **HPSEPARATE** (#41) -- whether the areas one HATCH picks or selects make one hatch (0, the
  default) or a hatch each (1), kept between runs; -HATCH Advanced's *Create separate
  hatches* sets it too.
- **Dynamic Input's pointer input** (#65) -- a coordinate typed for a second or next point is
  relative to the point before, as AutoCAD takes it: `10,5` is `@10,5`. `#` in front makes
  it absolute, `@` relative either way; **DYNPICOORDS** 1 makes them absolute, kept between
  runs. A coordinate typed into a length or angle field is taken the same way. `dist<angle`
  without `@` is now a point from the origin, as at AutoCAD's command line.
- **FILLETRAD, CHAMFERA, CHAMFERB, CHAMFERC, CHAMFERD and TRIMMODE** (#49) as variables, and
  FILLET and CHAMFER share one Trim mode, as in AutoCAD.
- **QDIM's datumPoint, Edit and seTtings** (#60) -- `Select new datum point:` (where Baseline
  dimensions start and Ordinate ones measure from), `Indicate dimension point to remove, or
  [Add/eXit] <eXit>:` with Add, and `Associative dimension priority [Endpoint/Intersection]
  <Endpoint>:` -- Intersection takes the points where the objects cross first.
- **Ordinate dimensions keep their origin** (#60) -- the point their value is measured from:
  QDIM's datum point, or the UCS origin of an AutoCAD drawing (DXF code 10), where it used to
  be 0,0 always.
- **JOIN of splines** (#52) -- splines of one degree whose ends meet become one spline.
- **PEDIT Multiple's Jointype** (#52) -- `Enter fuzz distance or [Jointype] <0.0000>:`,
  `Enter join type [Extend/Add/Both] <Extend>:`: ends apart by up to the fuzz distance meet
  where their segments' lines do (Extend), get a segment across (Add), or either (Both).
  **PEDITACCEPT** 1 turns a line or arc picked into a polyline without the question.
- The Insert Table window's **cell styles** (#44) -- the first row's (Title, Header or Data),
  the second row's, and Data for the rest, in place of the two tick boxes.
- **Feet, inches and fractions at every prompt** (#81) -- `1'-6"`, `1'6`, `6 1/2`, `12-3/8`
  and `@3/8<90` are read wherever a length or a point is asked for, a foot being twelve
  drawing units as the Engineering and Architectural formats show them.
- **DXF carries the drawing's units** (#81) -- `$INSUNITS`, `$LUNITS`, `$LUPREC`, `$AUNITS`,
  `$AUPREC`, `$ANGDIR`, `$ANGBASE` and `$MEASUREMENT` are written and read, so another program
  opens a Musa CAD drawing at the right scale and shows its lengths and angles the same way;
  `$PDMODE`, `$PDSIZE`, `$LIMMIN`, `$LIMMAX`, `$LIMCHECK` and `$FILLMODE` too.
- **Point display** (#40) -- **PDMODE** draws points as a dot, nothing, a plus, a cross or a
  tick, in a circle or a square (32 and 64 added), and **PDSIZE** sizes the marker in
  drawing units, or on screen whatever the zoom (0 or less); **PTYPE** asks both. POINT says
  `Current point modes:  PDMODE=0  PDSIZE=0.0000`, places one point and ends; the ribbon's
  **Multiple Points** runs **MULTIPLE** POINT, which goes on until Esc -- MULTIPLE repeats any
  command. The settings are saved with the drawing (format v40) and in DXF.
- **LIMITS** (#65) -- `Specify lower left corner or [ON/OFF]:` and the upper right; with
  checking on, a point outside the limits is refused at every prompt (`**Outside limits`).
  **SNAP** gains **Aspect** (a horizontal and a vertical spacing) and **Type** (Polar / Grid);
  Style and Legacy say what is not there yet.
- **Layers that are not plotted, and layer descriptions** (#69) -- the Layer Properties
  Manager's **Plot** and **Description** columns and -LAYER's **Plot** and **Description**;
  a layer set not to plot is left off every plot. Kept in the drawing and in DXF.
- **WIPEOUT Frames: Display but not plot** (#40) -- the frames on screen, not on paper.
- **PASTEBLOCK** (#55) -- the copied objects pasted as one block at a point.
- **LAYERP**, **LAYERPMODE** and **LAYERSTATE** (#69) -- the layer settings back as they
  were before the last change, one change at a time; named layer states saved with the
  drawing and restored by name. Home > Layers has Previous and Layer States.
- **GRID** with a spacing of its own (#65) -- `[ON/OFF/Snap/Major/aDaptive/Limits/Follow/
  Aspect]`: a spacing, the snap spacing or a multiple of it, a major line every so many,
  fewer lines zoomed out and more zoomed in, the grid kept within the limits, and different
  horizontal and vertical spacings. A spacing of 0 keeps the grid following the zoom.
- **DSETTINGS** (#65) -- the Drafting Settings dialog with its Snap and Grid, Polar
  Tracking, Object Snap and Dynamic Input tabs; `DS`, `SE` and `OS` open it.
- **MLEADERALIGN** (#61) -- the selected multileaders' text lined up along a direction.
- **MLEADER** (#61) -- arrowhead first, landing first or content first, a horizontal landing
  with the text beside it, and Maxpoints, Content type and landing options; Annotate >
  Leaders opens with it. **LEADER** takes any number of points with Undo, Format and
  Annotation, and several lines of text.
- **MTEXT's corner options** (#43) -- `[Height/Justify/Line spacing/Rotation/Style/Width/
  Columns]` at the opposite corner, the current text style's height by default; text typed
  for MTEXT and QLEADER keeps its spaces.
- **PREVIEW** (#74) -- the plot preview with zoom and a drag to pan, from the command line
  and Output > Plot > Preview, with Plot from it.
- **EXPORTPDF** and **PUBLISH** (#74) -- the sheet in front saved as a PDF; the model and the
  layouts ticked plotted into one PDF, a page each on its own paper size (Output > Plot >
  Batch Plot).
- **NCOPY** (#55, #77) -- objects inside block references copied out, in place or moved, the
  references left as they are.
- **The Tolerances tab** (#58) -- a dimension style's tolerance method (None, Symmetrical,
  Deviation, Limits, Basic), precision and upper and lower values, taken by every dimension
  without a tolerance of its own; Deviation stacks -lower under +upper beside the value. Kept in
  the drawing and in DXF.
- **DATAEXTRACTION** (#71) -- the block references counted by name and attribute values, into a
  CSV file and/or a table in the drawing: a parts list from the drawing's blocks.
- **The file commands at the command line** -- NEW, OPEN, QSAVE, SAVEAS (SAVE), CLOSE, CLOSEALL,
  QUIT (EXIT), IMPORT / DXFIN and EXPORT / DXFOUT, as AutoCAD names them; and RENAME, SETVAR,
  REDRAW, DIMREGEN, DBLIST, PLAN, DTEXT and DDPTYPE.
- **COLOR, LWEIGHT and LINETYPE** (#68) -- the colour, lineweight and linetype new objects take:
  the Select Color window (the index colours and true colour), Lineweight Settings and the
  Linetype Manager, -COLOR, -LWEIGHT, -LINETYPE on the command line, CECOLOR, CELWEIGHT,
  CELTYPE and LWDISPLAY.
- **QLEADER as AutoCAD has it** (#61) -- `Specify first leader point, or [Settings]`, the points up
  to the number set, the text width and the lines of text; Settings opens the Leader Settings
  window (annotation, width, justification, arrowhead, number of points, angle constraints).
- **MLEADERALIGN's Options** (#61) -- Distribute between two points, make leader segments
  Parallel, specify Spacing, and Use current; the choice is kept for the next time.
- **Isometric drafting** (#65, #39) -- ISODRAFT, ISOPLANE, SNAP Style Isometric, F5 / Ctrl+E and
  ISO on the status bar: the snap lattice, the grid and the crosshair on the isometric axes,
  ORTHO along the isoplane's two axes, and ELLIPSE's Isocircle.
- **Layer transparency** (#69) -- the Layer Properties Manager's Transparency column and -LAYER's
  TRansparency (0 to 90 percent): the layer's objects drawn see-through, TPY on the status bar
  (TRANSPARENCYDISPLAY) turning it off; plots print them opaque, as AutoCAD does by default.
  Kept in the drawing and in DXF (the layer's AcCmTransparency data).
- **The Quick Access Toolbar's drop-down** (#73) -- Customize Quick Access Toolbar: each tool
  ticked on or off, Plot Preview, Batch Plot, Match Properties, Layer, Properties and Data
  Extraction to add, and Show Below the Ribbon; the choice is kept for the next session.
- **Keyboard shortcuts of your own** (#73) -- **CUI** (Manage > Customization > User Interface):
  the commands with their descriptions, searchable; a key pressed in the Shortcut field and
  Assign gives it to the command (a key already in use is said first), Remove takes it
  away. Kept in the settings; Command Aliases opens ALIASEDIT.
- **Command aliases of your own** (#73) -- **ALIASEDIT** (Manage > Customization > Edit Aliases):
  an alias for any command, or one of Musa CAD's given to another command, added, removed or
  loaded from another PGP file such as AutoCAD's acad.pgp; kept in `musacaduser.pgp` in the
  settings folder and read at start-up. **REINIT** reads the file again.
- **Workspaces** (#73) -- **WORKSPACE** (`[setCurrent/SAveas/Rename/Delete/?]`), **WSCURRENT**,
  **WSSAVE** and Workspace Switching on the status bar: the palettes, the ribbon and the Quick
  Access Toolbar saved under a name and put back; Drafting & Annotation is the window as it
  starts. The current one comes back at the next start.
- **The text-height field** (#78) -- Annotate > Text: the height new text takes, typed or
  picked, and **TEXTSIZE**, which sets it at the command line.
- **Hatch swatches** (#78) -- the Hatch Editor tab's pattern list shows each pattern as it draws.
- **Tool Palettes** (#73) -- **TOOLPALETTES** (TP, Ctrl+3; View > Palettes and Manage >
  Customization): Draw, Modify and Annotation tools, every hatch pattern with its swatch (a
  click starts HATCH with it, at the internal point), and the drawing's blocks (a click
  inserts one). **TOOLPALETTESCLOSE** closes them; a workspace keeps them open or closed.
- **The UCS icon** (#72) -- X and Y arrows at the drawing's origin, or in the lower-left corner
  when the origin is off screen; the triangle in paper space. **UCSICON**
  (`[ON/OFF/All/Noorigin/ORigin]`) and View > Viewport Tools > UCS Icon turn it off and on.
- **Block units** (#81) -- a block keeps the units it was made in (the drawing's, or those of
  the drawing a file insert came from), and INSERT scales it to the drawing's: a block in
  millimetres comes into a drawing in inches at 1/25.4. Kept in the drawing and in DXF (the
  block record's insertion units). **INSUNITSDEFSOURCE** and **INSUNITSDEFTARGET** (millimetres
  to begin with): the units taken for a unitless drawing inserted or attached, and for this
  drawing when it is unitless.
- **BASE, and drawings inserted as blocks** (#75) -- BASE (`Enter base point <0.0000,0.0000,0.0000>:`)
  sets the drawing's insertion base point (INSBASE), kept in the drawing and in DXF. At
  INSERT's block name, `~` chooses a drawing file and a path names one: it comes in as a
  block named after the file, at its base point, its own blocks with it (the drawing's own
  definitions kept; `Block "X" already exists. Redefine it?` before one is replaced). Xrefs
  are attached at their INSBASE too. Insert > Block > From Drawing and Set Base Point.
- **MTEXT's box shows the text's flow** (#43) -- an arrow down from a top justification, up from
  a bottom one, both ways from the middle, while the opposite corner is asked for.
- **TABLE's outline** (#44) -- the table's grid follows the cursor while its insertion point is
  asked for, at the size it will be; placed from the Insert Table window, its first cell
  opens for typing.
- **Show Tabs and Show Panels** (#73) -- the ribbon's right-click menu: tabs and panels ticked on
  or off, kept for the next session. The tabs can be dragged into another order, kept too.
- **The ribbon's minimize states** (#78) -- the button after the tabs steps through Minimize to
  Tabs, to Panel Titles and to Panel Buttons, then the full ribbon.
- **LAYMRG and LAYDEL** (#55, #69) -- a layer's objects moved to a target layer, or erased, after
  AutoCAD's warning; one undo step. The emptied layer stays until PURGE.
- **Associative dimensions** (#59) -- a dimension follows the objects its points are on: MOVE,
  ROTATE, SCALE, MIRROR (erasing the source) and grip edits of a line, arc, circle or polyline
  take its points along, and it measures again; TRIM, EXTEND, LENGTHEN, BREAK, FILLET and
  CHAMFER too (a point at a trimmed end goes to the new end). A linear dimension keeps its direction. A point
  at a corner where another object stays is left where it is. **DIMASSOC** (2, the default:
  dimensions drawn are associative; 1, not; 0, drawn exploded), **DIMDISASSOCIATE** and
  **DIMREASSOCIATE**; saved with the drawing (format v40).
- **The dimension text's Vertical and Horizontal placement** (#58) -- the Text tab's Centered,
  Above, Outside (on the side of the line away from what is measured), JIS and Below (DIMTAD 0
  to 4), and Centered, At Ext Line 1 or 2, Over Ext Line 1 or 2 (DIMJUST); read from and
  written to DXF.
- **SPLINE's start and end Tangency, and toLerance** (#39) -- `Specify start tangent:` after the
  first point and `Specify end tangent:` (which ends it) once there are two: the fitted spline
  leaves and arrives in those directions, the preview turning with the cursor. toLerance
  (`Specify fit tolerance <0.0000>:`) fits the spline near its points rather than through them,
  with as few control points as keep it within the tolerance. Close makes a fitted spline smooth
  across its seam.
- **ARRAY's prompts and preview** (#51) -- ARRAYRECT draws 4 columns by 3 rows at once (spaced
  one and a half times the objects' size), ARRAYPOLAR 6 items round the centre, ARRAYPATH items
  all along the path; then `Select grip to edit array or [...]` changes COUnt, Spacing (or a
  Unit cell), COLumns, Rows (with Total), Items, Angle between, Fill angle, ROWs (rings),
  ROTate items, Method, Align items and Base point, the preview following, until eXit. Numbers
  can be Expressions. **-ARRAY** asks AutoCAD's classic prompts: rows (---) and columns (|||),
  the distance between rows or a unit cell, and polar's items, angle to fill or angle between.
- **HATCHEDIT's Disassociate, separate Hatches, hatch COlor and LAyer** (#41) -- separate Hatches
  makes each area of a hatch (with its islands) a hatch of its own.
- **Curved boundaries from a selection** (#41) -- HATCH's Select objects takes circles, whole
  ellipses, closed splines and closed polylines with arcs, the curves followed.
- **Hatch patterns from .pat files** (#41) -- a pattern name HATCH, -HATCH or HATCHEDIT does not
  know is looked for in the .pat files of the drawing's folder and of the support folder in
  Musa CAD's settings, and brought into the drawing (as AutoCAD keeps a pattern with its
  hatches); `?` lists them too.
- **Associative hatches** (#41) -- a hatch follows its boundary: MOVE, ROTATE, SCALE, MIRROR
  (erasing the source), grip edits, TRIM, EXTEND and the like of the objects around it take
  the hatch along, or its edge with the part that changed, in the same undo step. **HPASSOC** (1, the default; 0, the
  hatches made do not follow); DXF's associativity flag is read. Saved with the drawing.
- **Dimension grip menus** (#59) -- right-click a selected dimension's grip: on its text,
  Stretch, Move with Dim Line, Move Text Only, Move with Leader (the dimension keeps that text
  movement), Above Dim Line, Center Vertically and Reset Text Position; on its other grips,
  Stretch, Continue Dimension, Baseline Dimension (from that extension line) and Flip Arrow.
- **Shared grips and several hot grips** (#54) -- a grip that selected objects share (two lines'
  common end) drags all of them; Shift + click makes several grips hot, and a click on one then
  moves them all together (both ends of a line: the whole line). The grip menus of a line's
  and an arc's ends (Stretch, **Lengthen**) and an arc's middle (Stretch, **Radius**), and
  Stretch Vertex / Stretch on a polyline's. **Ctrl** at a hot grip's pick, or as a grip drag
  ends, copies (`** STRETCH (multiple) **`). The grip menus open when the cursor rests on a
  grip, or at once on a right-click.
- **-HATCH's Advanced options** (#41) -- `Enter an option [Boundary set/Retain boundary/Island
  detection/Style/Associativity/Gap tolerance/separate Hatches]:`, as AutoCAD asks them: the
  hatching style (Normal, Outer or Ignore for the islands inside an area), island detection
  (off: no islands), the boundaries kept as polylines, a boundary set (only the objects
  selected for it bound an area), HPASSOC, a gap tolerance (ends that far apart or closer are
  taken as meeting, so an area open by a small gap still hatches) and separate hatches. Unless
  separate hatches are asked for, the areas picked in one HATCH are now one hatch, as in AutoCAD.
- **-HATCH's Origin, hatch COlor and LAyer** (#41) -- the pattern origin set, or a corner of the
  boundary's extents; a colour and a layer for new hatches; remembered.
- **Custom hatch patterns from DXF** (#41) -- an AutoCAD drawing's own patterns come with it (the
  line families DXF carries with each hatch) and draw; kept in the drawing and written back.
- **The hatch pattern gallery** (#78) -- the Hatch Editor tab's pattern drop-down shows the
  patterns' swatches in a grid.
- **The down arrow's option list** (#65) -- at a prompt with options, the down arrow lists them
  at the cursor (Dynamic Input's menu); the one picked is entered.
- **TEXTFIT on Aligned and Fit text** (#77) -- the text's two points move to the start and the
  end picked.
- **The Insert Table window's preview and Specify window** (#44) -- the table style's title,
  header and data rows, at its text heights and in its colours, redrawn as the style and the
  rows change; Insertion behavior Specify window fits the columns' width and the data rows to a
  window.
- **Excel workbooks as data links** (#71) -- a data link to an .xlsx file takes its first
  sheet: text, numbers and booleans, cell for cell, as from a CSV file; DATALINKUPDATE reads it
  again. Writing back goes to CSV links only -- a workbook is never overwritten.
- **Spline leaders** (#61) -- MLEADER's Leader type sPline (the landing left straight) and None
  (no leader line), also a multileader style's Leader type; LEADER's Format Spline and None (no
  arrowhead); kept in the drawing and written to DXF's leader path type and arrowhead flag.
- **Attribute values kept by tag when a block is redefined** (#75) -- BLOCK under the same name,
  REFEDIT, the Block Editor and INSERT of a drawing file: each reference's values follow their
  tags into the new definition.
- **BLOCKREPLACE** (#75) -- the block to be replaced and the one to replace it, picked from
  lists (-BLOCKREPLACE: typed); every reference of the first, nested ones too, becomes one of the
  second where it was, attribute values kept by tag. The first's definition stays until PURGE.
- **The Block Editor tab** (#75) -- while BEDIT is open the ribbon shows its own Block Editor tab:
  Edit Block and Save Block, and Close Block Editor.
- **Layer group and property filters** (#69) -- the Layer Properties Manager's New Group Filter
  makes a named filter of the selected layers; New Property Filter one of the layers whose name
  matches a pattern and whose on, freeze, lock and plot settings are as asked. Listed after the
  built-in filters (Invert filter works on them too); Delete Filter takes one away. Kept in the
  drawing.
- **Layer states Import and Export** (#69) -- the Layer States Manager's Import... and Export...
  and -LAYERSTATE's Import / EXport read and write AutoCAD's layer state files (.las): each
  layer's on, frozen, locked, plot and new-viewport settings, colour (a true colour too),
  linetype, lineweight and transparency, and the current layer.
- **View categories** (#72) -- New View's View category, kept with the view; the View Manager
  lists the views by category.
- **Layer snapshots with views** (#72) -- New View's Save layer snapshot with view (and NEWVIEW):
  restoring the view restores the layers as they were.
- **-TABLE's Auto and table style colours** (#44) -- the columns and data rows fitted to a
  window; the Table Style window's grid and text colours.
- **The Block Editor** (#75) -- BEDIT (BE; Insert > Block Definition > Block Editor) and -BEDIT:
  a block's objects at its own coordinates to edit, the rest of the drawing hidden; BCLOSE
  saves what is shown as the block (or discards it), BSAVE saves and stays.
- **SPLINE's Object** (#39) -- the polylines picked made splines through their vertices.
- **DONUT drags at the cursor** (#40) -- the ring follows the cursor while its centre is asked
  for.
- **Feature control frames in rows** (#62) -- the Geometric Tolerance window's Height, Projected
  Tolerance Zone and Datum Identifier, as rows under the frame; rows (AutoCAD's `^J`) in DXF
  too, and an AutoCAD frame's empty compartments are no longer drawn.
- **A page setup for each layout** (#74) -- in a layout, the Page Setup Manager's Set Current
  gives the layout that setup: its paper, orientation and plot settings.
- **Multileader styles** (#61, #78) -- MLEADERSTYLE (MLS): the Multileader Style Manager -- the
  arrowhead and its size, leader points, landing and its length, Mtext or None, text height
  and landing gap; MLEADER draws with the current style. Annotate > Leaders: the Multileader
  Style combo and the launcher. Kept in the drawing.
- **Zero feet and zero inches** (#58) -- the Primary Units tab's 0 feet and 0 inches (DIMZIN):
  `0'-6"` reads `6"` and `1'-0"` reads `1'`, as AutoCAD's imperial drawings show them; in DXF
  too. Drawings saved before keep showing both.
- **Alternate units below the primary value** (#58, #81) -- the Alternate Units tab's Placement:
  After primary value or Below primary value (`\X` in DIMAPOST, as AutoCAD writes it).
- **EXTRIM** (#77) -- everything crossing a cutting edge trimmed away on the side picked, inside
  or outside a closed edge.
- **VPSYNC** (#77) -- layout viewports lined up with a master viewport, at its scale.
- **XLIST** (#77) -- an object inside a block reference: what it is, the block, and its layer,
  colour and linetype.
- **ATTOUT** and **ATTIN** (#77) -- block attribute values out to a tab-separated file for a
  spreadsheet, and back in (by handle, while the drawing stays open).
- **MPEDIT** and **DIMREASSOC** (#77) -- PEDIT's Multiple from the start; dimensions' text
  overrides taken away so they show their measurements again.
- **DIMBREAK** (#60) -- `Select dimension to add/remove break or [Multiple]:` and `Select object to
  break dimension or [Auto/Manual/Remove] <Auto>:`: the dimension and extension lines broken
  where other objects cross them (3.75 for a 2.5 arrow), between two points, or the breaks
  taken away; Multiple for several dimensions. Kept in the drawing; Annotate > Dimensions.
- **Data links** (#71) -- **DATALINK** (DL) opens the Data Link Manager: links to CSV files
  (a spreadsheet's Save As > CSV), made, pointed at another file or deleted; Insert Table's
  **From a data link** makes a table of the file's rows and columns. **DATALINKUPDATE** (DLU)
  -- `[Update data link/Write data link]`, then `Select objects or [Data link/all data
  linKs]:` -- reads linked tables again (one undo step) or writes them back to their files.
  Insert > Data: Data Link, Download from Source, Upload to Source. Kept in the drawing.
- **The Field window** (#62, #71) -- FIELD opens it: Date, CreateDate and SaveDate with a date
  format (M/d/yyyy, MMMM d, yyyy, h:mm tt and the rest, or one of your own), Filename with or
  without its path or extension, the drawing's Title, Subject, Author, Keywords, Comments,
  Hyperlink Base and custom properties (DWGPROPS) in upper, lower, first-capital or title
  case, and Login; the preview shows the value. Fields in AutoCAD's own form,
  `%<\AcVar Date \f "M/d/yyyy">%`, are read in any text.
- **The Geometric Tolerance window** (#62) -- TOLERANCE opens it as AutoCAD does: the
  characteristic picked from the fourteen symbols, two tolerances with the diameter symbol
  and a material condition, three datums with theirs; then `Enter tolerance location:`.
- **Layer filters** (#69) -- the Layer Properties Manager's Filter: All, All Used Layers, Layers
  On / Off, Frozen / Thawed, Locked / Unlocked, and Invert filter; with the search.
- **The Interface panel** (#72) -- View > Interface: File Tabs, Layout Tabs and Status Bar shown
  or hidden.
- **The navigation bar** (#72) -- NAVBAR and View > Viewport Tools > Navigation Bar: Pan and the
  Zoom tools at the drawing's right edge.
- **Grip modes' Copy and Reference** (#54) -- STRETCH's Copy leaves the object where it is and
  adds a stretched copy at each pick; ROTATE's and SCALE's Reference ask the angle or length
  there is, then the one wanted (typed, or a point's angle or distance from the base point).
- **GRIPS, GRIPSIZE, GRIPCOLOR and GRIPHOT** (#54) -- grips shown or not, their size, and
  their colour and the hot grip's.
- **Plotting in inches** (#81) -- the Plot window's scale and offset in millimetres or inches,
  inches to begin with on an ANSI or ARCH sheet.
- **State icons in the layer combo** (#78) -- each layer with its bulb, sun or snowflake,
  padlock and colour; a click on one in the list turns the layer off, freezes or locks it
  there and then.
- **Minimize the ribbon** (#78) -- the toggle after the last tab, or a double-click on a tab,
  leaves the tab row alone; a click on a tab brings the panels back.
- **Search commands** (#78) -- a field at the right of the quick-access strip, as AutoCAD's
  InfoCenter: part of a command's name or of what it does lists the matches; Enter or a pick
  runs it.
- **Search for layer** (#69) -- the Layer Properties Manager's search field shows the layers
  whose name holds the text, or matches it with `*` and `?`.
- **User-defined hatching** (#41) -- HATCH's, -HATCH's and HATCHEDIT's `User defined`: the
  lines' angle, their spacing and Double (crossed at right angles); written to DXF as
  AutoCAD's user-defined type and read back from it.
- **REVCLOUD Freehand follows a drag** (#40) -- press at the start point and drag: the cloud
  runs along the cursor, closed when the drag comes back to its start, open otherwise.
- **DIMEX** and **DIMIM** (#77) -- dimension styles written to a file and taken into another
  drawing, those of the same name kept or overwritten.
- **TFRAMES** (#77) and **UPDATEFIELD** (#71) -- wipeout and image frames off or on together;
  the fields in the selected objects worked out again.
- **Delete in the Text Style window** (#62) -- a style that is not Standard, not current and
  not used goes.
- **The Page Setup Manager** (#74) -- PAGESETUP names, changes and deletes page setups in the
  Plot window's settings and sets the one PLOT starts from in model space.
- **DIMJOGLINE** (#60) -- a jog in a linear or aligned dimension's line, where asked; Remove
  takes it away.
- **DIMINSPECT** (#60) -- inspection dimensions: the value framed with round or angular ends,
  or left unframed, a label on its left and an inspection rate on its right, set in the
  Inspection Dimension window or with -DIMINSPECT, and Remove Inspection. Annotate >
  Dimensions has Inspect in its slide-out.
- **CHANGE** (#55) -- a change point for lines' ends and circles' radii; the insertion point,
  style, height, rotation and text of the selected texts; the insertion point and rotation of
  blocks; Properties as CHPROP.
- **SPLINEDIT** (#55) -- add, delete and move control points, reverse, or make a polyline.
- **HATCHEDIT** (#41, #55) -- a hatch's pattern, scale and angle, or a polyline round each of
  its loops.
- **BURST** and **TEXTMASK** (#77) -- blocks exploded with their attribute values as text;
  a wipeout behind text.
- **MOCORO** and **FLATTEN** (#77) -- move, rotate and scale in one command; polylines'
  elevation and thickness to 0.
- **TCOUNT, TEXTFIT, GATTE and VPSCALE** (#77) -- texts numbered in order (before, after or
  instead of the text, or in place of a search string); a text stretched or shrunk to a point
  by its width factor; an attribute's value changed on every reference of a block; a layout
  viewport's scale.
- **GRADIENT** (#41) -- HATCH with the gradient fill, from the command line and Home > Draw.
- **TXTEXP** (#77) -- text turned into polylines as it is drawn: along the strokes of the
  built-in font, or round the outlines of a TrueType font's letters.
- **The View Manager and NEWVIEW** (#72) -- VIEW lists the saved views to make current, add
  and delete; NEWVIEW saves the view on screen by name; -VIEW keeps the command line.
- **The Layer States Manager** (#69) -- LAYERSTATE lists the named layer states to restore,
  add, rename and delete; -LAYERSTATE keeps the command line.
- **-MTEXT** (#43) -- multiline text at the command line, line by line.
- **HELP** and **F1** (#65) -- open the command reference in the browser.
- **ZOOM's options and PAN** (#72) -- ZOOM Window, Center, Previous and Scale (`2x` against
  the view, `2` against the limits); PAN and -PAN; REGENALL.
- **PEDIT's vertex editor as AutoCAD has it** (#52) -- an X on the current vertex, Next and
  Previous, Insert after it, Move it, the next segment's Width, and Break or Straighten
  between it and a second vertex.
- **LAYWALK** (#55) -- show only the layers chosen in a list; restored on exit.
- **Hot grips** (#54) -- click a grip instead of dragging it, and `** STRETCH **` asks where it
  goes; Enter or Space cycles to MOVE, ROTATE, SCALE and MIRROR about the grip, with Base
  point, Copy and Undo.
- **HATCH's prompts** (#41) -- `Pick internal point or [Select objects/Undo/seTtings]:`;
  seTtings asks the pattern (`?` lists them), its scale and angle, and they are kept for the
  next hatch, ANSI31 to begin with as in AutoCAD; Undo takes the last pick back; **-HATCH**
  with Properties and Select objects.
- **PEDIT Ltype gen** (#52) -- off, a polyline's dash pattern starts again at every vertex, as
  AutoCAD draws it; a DXF polyline without the flag is read that way.
- **LWT and SC on the status bar** (#69) -- lineweights shown or not, kept in step with Home >
  Properties' Lineweight Display; selection cycling on or off, as Ctrl+W and SELECTIONCYCLING
  set it.
- **Style combos on Annotate** (#78) -- the Text panel's Text Style combo and the Dimensions
  panel's Dimension Style combo set the style new text and dimensions take; the Text panel's
  launcher opens the Text Style window. Find Text, Center Mark, Blend Curves, Delete Duplicate
  Objects and Pan on the ribbon now run FIND, CENTERMARK, BLEND, OVERKILL and PAN.
- **Text drawn Backwards and Upside down** (#62) -- the text style effects, in the Text Style
  window and at -STYLE, kept in the drawing and in DXF.
- **The Text Style window** (#62) -- STYLE lists the styles with their font, height, width
  factor and oblique angle, with Set Current, New and Apply; -STYLE keeps the command line.
- **FIND** (#62) -- find and replace text in text, multiline text, leaders, table cells,
  block attributes and dimension text; the objects found are selected.
- **TCASE** (#77) -- the selected text in Sentence, lower, UPPER, Title or tOGGLE case.
- **BREAKLINE** (#77) -- a line past two points with a zigzag break symbol, as the Express
  Tools draw it.
- **ADDSELECTED** (#45) -- draw another object of the kind picked, on its layer and with its
  colour, linetype and lineweight.
- **SKETCH** (#45) -- press and drag to draw freehand; each stroke becomes lines, a polyline
  or a spline, its points the sketch increment apart.
- **-TABLE** (#44) -- AutoCAD's prompts: the columns, the data rows, then the insertion
  point with Style, Width and Height; a title and a header row come with the data rows.
- **The Insert Table window and TABLEEDIT** (#44) -- TABLE opens the window (the style,
  columns, rows, and the title and header rows), then asks the insertion point; -TABLE keeps
  the command line. TABLEEDIT opens a cell's editor as a double-click does.
- **TABLESTYLE** (#44) -- the Table Style window: Set Current, New, Modify (text heights,
  cell margin, lineweight) and Delete; the current table style is kept with the drawing,
  TABLE uses it (its Style option takes any of them), and Annotate > Tables has the Table
  Style combo.
- **Dimension units** (#81, #58) -- the Dimension Style Manager's Primary Units tab takes
  the unit format (Architectural `1'-6 1/2"`, Fractional, Engineering, Scientific or
  Decimal), the fraction format, round off, a prefix and suffix and the measurement scale
  factor, and angles in degrees, minutes and seconds, gradians or radians; the new
  **Alternate Units** tab shows the length again in brackets (`25.00 [0.98]`). The same
  settings as DIMLUNIT, DIMFRAC, DIMRND, DIMLFAC, DIMAUNIT, DIMADEC, DIMALT, DIMALTU,
  DIMALTD, DIMALTF and DIMALTRND at the command line; kept in the drawing and in DXF.
- **-DWGUNITS** (#81) -- the drawing taken to another unit in one step, its objects scaled
  to match.
- **Units across drawings** (#81) -- copying between drawings in different units, or
  attaching one as a reference, scales the objects into the drawing's own units
  (millimetres into inches at 1/25.4); unitless drawings are not scaled.
- **Splines from AutoCAD drawings stay splines** (#39, #48) -- a spline whose knots are not
  evenly spaced (as nearly every spline AutoCAD draws through fit points is) now opens as a
  spline with its own knots, where it opened as a polyline, and is saved and written to DXF
  with them.
- **TRIM, EXTEND, LENGTHEN and BREAK on splines** (#48, #52) -- a spline is trimmed at the
  edges that cross it and broken between two points or at one, each piece the same curve over
  its part; a closed spline trims and breaks open into one. EXTEND and LENGTHEN keep the curve
  as it was and go straight on along the direction its end leaves by, as AutoCAD extends a
  spline; LENGTHEN shortens one along the curve. SPLINEDIT adds a control point to such a
  spline without changing its shape.
- **-HATCH's draW boundary** (#41) -- `Retain polyline boundary? [Yes/No] <N>:`, then the
  boundary point by point (`Specify next point or [Arc/Close/Length/Undo]:`), then `Specify
  start point for new boundary or <Accept>:` for an island; the hatch fills what was drawn,
  with no objects around it unless the boundaries are retained.
- **-HATCH's remove Boundaries** (#41) -- `Select objects or [Add boundaries]:`: an island's
  object picked comes out of the hatch the last pick made; Undo puts it back.
- **ATTREDEF** (#75) -- `Enter name of the block you wish to redefine:`, the objects with the
  new attribute definitions, `Specify insertion base point of new Block:`: the block made again
  of them, its references keeping their values by tag and new attributes taking their
  defaults; `New block has no attributes.` when none were selected.
- **Flip Arrow on radial and angular dimensions** (#59) -- the grip menu's Flip Arrow turns
  the arrowhead nearer the grip of a radius, diameter or angular dimension, as it does for a
  linear one.
- **Data links to a sheet and a range** (#71) -- the Data Link Manager's Link Options (asked
  for a new link, and by its own button): an Excel workbook's sheet to link to, and the whole
  sheet (or file) or a range of its cells (`B2:E20`), as AutoCAD's New Excel Data Link asks
  them; kept with the link. A link to part of a file is not written back to it.
- **Linetypes loaded from .lin files** (#68) -- **-LINETYPE** Load (`Enter linetype(s) to load:`,
  wild cards too, then the file; one already loaded is reloaded if you say so) and Create
  (`Descriptive text:`, `Enter linetype pattern (on next line):`), and the Linetype Manager's
  **Load...**, which lists a .lin file's linetypes (AutoCAD's own acad.lin and acadiso.lin
  read as they are) or Musa CAD's own: BORDER, CENTER, DASHDOT, DASHED, DIVIDE, DOT, HIDDEN and
  PHANTOM, each in its 2 and X2 sizes. A loaded linetype draws its dashes, gaps and dots, is
  offered wherever a linetype is chosen (the Properties palette, the ribbon, the Layer
  Properties Manager, CHPROP, -LAYER, CELTYPE, Quick Select) and is kept in the drawing. An
  AutoCAD drawing's linetypes now come with it and draw as they do there; before, any but
  DASHED, CENTER and HIDDEN was drawn solid. A linetype named BYLAYER on an object in a DXF
  file now leaves it ByLayer.
- **MTEXT format codes** (#43) -- an MTEXT from an AutoCAD drawing is drawn as AutoCAD draws
  it: its runs in their own heights (`\H`), widths (`\W`), slant (`\Q`), letter spacing
  (`\T`), colours (`\C`, `\c`) and fonts (`\f`), underlined, overlined or struck through
  (`\L`, `\O`, `\K`), with stacked fractions and tolerances (`\S1/2;`, `\S+0.1^-0.1;`) and
  grouping braces; a line is as tall as its tallest run. The codes were taken out on
  opening before; they are now kept, so they go back to DXF as they came.
- **The block gallery** (#78) -- Insert's drop-down on Home > Block and Insert > Block shows
  the drawing's blocks as pictures, as AutoCAD's gallery does; a pick inserts that block.
  More Options... opens the Insert window, From Drawing... inserts a drawing file.
- **MLEADEREDIT** (#61) -- `Select a multileader:`, then `Specify leader arrowhead location or
  [Remove leaders]:` for each leader to add, straight to the landing with its own arrowhead,
  or `Specify leaders to remove or [Add leaders]:`. Annotate > Leaders has Add Leader and
  Remove Leader. Kept in the drawing; in DXF each added leader is a LEADER of its own.
- **TABLEEXPORT** (#44) -- `Select a table:`, then a file: the table's cells written as CSV,
  which a spreadsheet opens.
- **FILLET with ellipses and splines** (#49) -- an elliptical arc, a whole ellipse or a spline
  rounded with a line, an arc, a circle or another of them: the arc tangent to both, each cut
  back to it on the side picked (a whole ellipse, like a circle, is left whole).
- **BREAK on ellipses** (#52) -- an elliptical arc breaks between two points or at one, and a
  whole ellipse loses the part counter-clockwise from the first point to the second, as a
  circle does.

### Fixed
- HATCH: after its Undo, the next area picked joins the hatch the Undo brought back, as one
  hatch, where it used to start a hatch of its own.
- JOIN chains into a polyline only ends that meet, as in AutoCAD; ends a pick's width apart
  were joined.
- JOIN and PEDIT's Join kept every piece of the chain: one that met the start of the chain
  lost its far end, depending on which object the selection began with.
- **Saved page setups** (#74) -- the Plot window's page setups and the Page Setup Manager now
  list the setups saved with the drawing; they were saved but never shown.
- DIMCONTINUE and DIMBASELINE put the new dimension on DIMLAYER's layer, as every other
  dimension command does, instead of the previous dimension's.
- LAYUNISO works after switching to another drawing tab and back; LAYISO's list and
  DIMLAYER now stay with each drawing.
- PEDIT Multiple: after its Undo, the polylines as they were are still selected, so the next
  option works on them.
- FILLET joining a line and a wide polyline (or two polylines) keeps the polylines' widths.
- EXTEND of an elliptical arc with Edge set to Extend reaches the extension of a boundary
  line or arc, as it does for lines and arcs.
- Ctrl+C followed at once by Ctrl+V pastes what was just copied, even when another program
  or Musa CAD window had put something on the clipboard before.

## 0.7.0 - 2026-10-11

### Added
- **TRIM and EXTEND by a path** -- press on empty space and drag across the objects: each one
  the path crosses is trimmed where it is crossed, all in one undo step. Two clicks on empty
  space draw a straight fence, and **Fence** takes typed points. As in AutoCAD's Quick mode,
  an object with nothing to trim it to is deleted, and **Shift** swaps trim and extend for
  that pick or path. EXTEND works the same way.
- **TRIM and EXTEND's modes and options, as AutoCAD has them** (#48) -- `Current settings:
  Projection=UCS, Edge=None, Mode=Quick` and `[cuTting edges/Crossing/mOde/Project/eRase]`
  (EXTEND: `[Boundary edges/Crossing/mOde/Project]`). **mOde Standard** asks for the cutting
  edges first (Enter takes every object; objects selected beforehand are taken as they are)
  and deletes nothing it cannot trim; there two clicks on empty space draw a crossing
  window. **Edge Extend** lets a chosen edge cut along its extension -- a line along its
  whole length, an arc round its whole circle. **Crossing** trims each object crossing a
  window once and removes what lies wholly inside; **eRase** erases without leaving the
  command. A cutting edge that is itself trimmed stays an edge. TRIMEXTENDMODE, EDGEMODE
  and PROJMODE are kept for the session.
- **TRIM, EXTEND and FILLET on more kinds of object** (#48, #49) -- ellipses and elliptical
  arcs trim (a whole ellipse to an arc) and extend round their ellipse; construction lines
  and rays trim (to rays and lines), cut and bound other objects, and fillet with lines; a
  polyline whose end segment is an arc extends round its circle; two parallel lines fillet
  with a half circle as wide as the gap; a line filleted with an open polyline's end segment,
  or two polylines' end segments, become one polyline with the corner rounded. Splines are
  the kind still missing.
- **TRIM, EXTEND, FILLET and CHAMFER show what a pick would do** -- hovering an object at
  TRIM's prompt draws the part that would be trimmed away (in Quick mode, the whole object
  when nothing cuts it), at EXTEND's the extension that would be added (Shift shows the
  other one); at FILLET's and CHAMFER's second-object prompt, the two objects as they would
  be and the arc or bevel (Shift: the sharp corner).
- **LENGTHEN as AutoCAD has it** (#52) -- a pick at `Select an object to measure or
  [DElta/Percent/Total/DYnamic]:` reports the length (and an arc's included angle); Angle
  for an arc's delta or total; **DYnamic** asks where the end goes; one object after another
  with **Undo**; open polylines and elliptical arcs as well as lines and arcs.
- **JOIN as AutoCAD has it** (#52) -- `Select source object or multiple objects to join at
  once:`, then picks and windows; lines along one line become one line (gaps and all), arcs
  on one circle one arc (round the whole circle, a circle), elliptical arcs on one ellipse
  one elliptical arc; **cLose** makes an arc a circle and an elliptical arc an ellipse;
  only touching mixed objects chain into a polyline.
- **DIVIDE and MEASURE [Block]** (#52) -- block references at the marks instead of points,
  turned to the curve when aligned; MEASURE starts from the end nearer the pick.
- **PEDIT Fit and Multiple** (#52) -- **Fit** puts two arcs on each segment, through every
  vertex and smooth at each. **Multiple** applies Close, Open, Width, Fit, Spline, Decurve
  and Reverse to every polyline selected (lines and arcs become polylines), and its Join
  takes a fuzz distance. Picking a line or arc asks whether to turn it into a polyline.
- **Modify tools** (#55) -- **REVERSE** turns lines, polylines and splines round.
  **OVERKILL** deletes duplicate objects and makes collinear lines that overlap (or, if asked,
  meet end to end) one line. **COPYTOLAYER** copies objects to a layer, picked or named
  (made if there is none), in place or moved; **LAYMCH** moves them to one. **CHPROP**
  changes colour, layer, linetype, linetype scale and lineweight at the command line, in
  one undo step. **BLEND** joins the ends of two objects with a spline, Tangent or Smooth.
  **REDO** and **MREDO** are commands as well as Ctrl+Y.
- **The layer tools** (#55) -- **LAYOFF** and **LAYFRZ** turn off or freeze the layer of
  each object picked (Undo takes the last back; the current layer is never frozen),
  **LAYLCK** / **LAYULK** lock and unlock the picked object's layer, **LAYMCUR** makes it
  current, **LAYCUR** moves the selected objects to the current layer, **LAYISO** turns off
  every layer but the selected objects' and **LAYUNISO** turns them back on, **LAYON** and
  **LAYTHW** turn on and thaw every layer. Off, Isolate, Freeze and Make Current are live on
  the Home tab's Layers panel, the rest in its slide-out.
- **LAYER and -LAYER** (#69) -- **LAYER** (`LA`) opens the Layer Properties Manager, and
  **-LAYER** works on layers at the command line: `?` lists them, **Make**, **Set**, **New**,
  **Rename**, **ON** / **OFF**, **Freeze** / **Thaw**, **LOck** / **Unlock** (by name lists
  with `*` and `?`), **Color**, **Ltype** and **LWeight**.
- **Draw tools** (#45) -- **TRACE** draws wide segments (one polyline of the width);
  **SOLID** draws filled triangles and quadrilaterals; **BOUNDARY** makes closed polylines
  round the area HATCH's pick point would fill and round its islands; **CENTERMARK** marks
  centres with centre lines, and **CENTERLINE** draws the centre line between two lines,
  in the Center linetype.
- **ELLIPSE** (#39) previews the ellipse at the Rotation step, and **PELLIPSE** 1 makes it a
  polyline of arcs. SPLINE asks `Enter degree of spline <3>:`.
- **REVCLOUD** (#40) draws the **Calligraphy** style (each lobe tapered, as with a broad
  pen), remembers the cloud type, and its prompt follows the type: `Specify first corner
  point` for Rectangular, `Specify start point` for Polygonal, `Specify first point` for
  Freehand.
- **Dimensions, the rest of AutoCAD's options** (#56, #57) -- **Angle** at every dimension's
  placement prompt stands its text at an angle of its own. **DIMARC** gains **Partial**, for
  the part of an arc between two points, and **Leader**, a radial leader from the text in to
  the arc. **DIMCONTINUE** and **DIMBASELINE** take `[Select/Undo]` (and **Offset** for the
  baseline spacing) -- Select goes on from the extension line nearer the pick -- and chain
  angular and ordinate dimensions too. **DIM** places one dimension after another until
  Enter: a line aligned (a second line makes the angle between them), a circle by its
  diameter, an arc by its radius, two points linearly, previewing the dimension a hovered
  object would get; Angular, Baseline, Continue and Ordinate run inside it, **aliGn** and
  **Distribute** arrange dimensions already drawn, **Layer** sets **DIMLAYER**, the layer new
  dimensions go on. Files keep the text angle and the leader: the format is now v39, and
  DXF carries the angle (code 53).
- **Editing dimensions already drawn** (#60) -- **DIMEDIT** `[Home/New/Rotate/Oblique]` puts
  the selected dimensions' text home, replaces it (`<>` for the measurement), rotates it, or
  slants a linear or aligned dimension's extension lines (**Oblique**; kept in the drawing and
  in DXF, code 52). **DIMTEDIT** moves one dimension's text to a point, or slides it
  **Left**, **Right** or to the **Center** of its line, or puts it **Home** or at an
  **Angle**. **DIMSPACE** stacks parallel dimensions out from a base dimension at a spacing --
  Auto is twice the text height -- or at 0 lines them up with it. **DIMCENTER** marks the
  centre of an arc or circle, with centre lines if asked. **DIMOVERRIDE** gives the selected
  dimensions values of their own for DIMTXT, DIMASZ, DIMBLK, DIMDEC, DIMTAD, DIMATFIT and the
  three colours, or clears theirs.
- **QDIM** (#60) dimensions the selected geometry at once -- a chain, staggered pairs, from a
  baseline, ordinates, or every circle's and arc's radius or diameter -- horizontal or
  vertical by where the dimension line is placed.
- **ORTHO, SNAP and GRID** (#65) at the command line: ORTHO and GRID `[ON/OFF]`, SNAP a
  spacing (which turns snap on) or `[ON/OFF]`; the status bar follows.
- **The system clipboard** -- Ctrl+C / Ctrl+X (COPYCLIP / CUTCLIP) put the objects on the
  system clipboard as Musa CAD objects and as a picture, so they paste into another Musa CAD
  window, a document, an email or an image editor. Ctrl+V (PASTECLIP) asks for the insertion
  point while the objects follow the cursor. It also pastes what other programs copy: an
  image is embedded in the drawing, and text becomes a multiline text. **COPYBASE** /
  **CUTBASE** take a base point first, and **PASTEORIG** pastes at the original coordinates.
- **Crash reports** -- if Musa CAD stops unexpectedly it writes a report: the version and
  system, the graphics driver, the drawing's file name, the last commands and the call stack.
  The next start shows it, ready to save or copy and attach to an issue. **Save Bug
  Report…** in the application menu writes the same report at any time.

### Fixed
- Picking an ellipse or elliptical arc no longer misses it near half of its outline: the
  nearest point was looked for on every other chord of the curve only, so a pick close to
  the curve, or to an arc's end, could find nothing under it.
- The drawing area starts on NVIDIA graphics under Wayland (the Flatpak on a KDE or GNOME
  Wayland session) instead of saying OpenGL is missing and closing: Musa CAD now asks for
  desktop OpenGL by name, where Qt would otherwise ask NVIDIA's driver for OpenGL ES (#82).
  Thanks to @devgarden-de for tracing it.
- PURGE no longer removes a layer that only objects inside a block definition are on, and
  removing a layer (PURGE, or deleting it in the Layer Manager) now renumbers the objects in
  block definitions, in the undo history, in what OOPS would bring back and in the layers a
  viewport freezes, with the rest. Before, the block's objects, and objects brought back by
  undo or OOPS, could land on the wrong layer or on one that no longer existed; an object
  whose own layer was removed now comes back on layer 0.
- A command's own **Undo** -- in TRIM, EXTEND, LENGTHEN, FILLET, CHAMFER, COPY, OFFSET,
  PEDIT, TEXTEDIT, DIM, DIMCONTINUE and DIMBASELINE -- no longer takes back work done before
  the command when one of its steps changed nothing (a pick on empty space, an object it
  could not change); it says there is nothing to undo. LAYOFF and LAYFRZ's Undo only takes
  back what that run of the command did.
- Moving, copying, rotating, pasting or grip-editing an ellipse or a construction line no
  longer piles up copies of it in the preview as the cursor moves.
- EXTEND on an arc no longer stops where the chord of a curved boundary would meet it, only
  where the boundary itself does; polylines and ellipses bound an extending arc too.
- EXTEND on an arc no longer stops at the extension of a line the arc never meets; it stops
  where the line is (or along its extension with Edge Extend).

### Changed
- Building from source with GCC takes far less memory: its variable tracking (debugger
  detail for optimised code) is off for the geometry engine, whose compile at -O2 -g (how
  Flathub builds) now peaks at 8.6 GB instead of 16.5 GB.
- The Flathub listing and the desktop's own search know Musa CAD by what it does: keywords
  (CAD, 2D, drafting, technical drawing, engineering, architecture, mechanical, floor plan,
  blueprint, DXF, DWG) in the desktop file and the metainfo, and the brand colours Flathub
  shows behind the icon (a pale blue in light mode, a deep teal in dark).

## 0.6.0 - 2026-10-02

### Added
- **On Flathub** -- `flatpak install flathub org.musacad.MusaCAD` (#1).
- **Update check** -- once a day, in the background, Musa CAD asks where it was installed
  from for the latest version: Flathub for the Flatpak, the GitHub release for the AppImage,
  the Windows installer and the macOS disk image. A newer version appears as a small
  **Update available** note in the status bar -- no window over the drawing, no focus taken.
  Clicking it shows what's new and the one step that updates this copy: the
  `flatpak update org.musacad.MusaCAD` command to copy, or the AppImage / installer / disk
  image to download. **Skip This Version** silences that release; **Check for Updates** in
  the application menu asks on demand. Builds from source do not check on their own.
- **Windows updates in place** -- on the installed Windows package the update window has
  **Download and Install**: Musa CAD downloads the new setup from the release, checks it
  (the size and SHA-256 the release publishes, and that the file is a Windows program
  carrying the announced version; a valid signature too once the program is signed), asks
  to save unsaved drawings, and runs the setup silently over this installation -- Windows
  asks once for administrator permission. The setup waits for Musa CAD to exit, updates
  the same folder and starts the new version. A setup run by hand finds an existing
  installation the same way: it says so on its first page, updates it where it is (no
  folder to choose), and keeps the file types the previous version registered.
- **OPTIONS** (`OP`, and **Options** in the application menu) -- the update check and the
  performance overlay.
- **Polyline widths** (#37) -- a polyline carries a starting and an ending width for every
  segment and is drawn as a filled band: straight segments as trapezoids mitred where two
  of one width meet, arcs as ring sectors, tapers running evenly along either. PLINE has
  AutoCAD's **Width** and **Halfwidth** in line and arc mode (`Specify starting width
  <0.0000>:`, `Specify ending width <start>:`, a typed value or a point's distance from
  the last vertex), the ending width staying in force for the segments and the polylines
  that follow (`PLINEWID`, echoed as `Current line-width is ...`). A wide polyline is
  picked anywhere on its band; MOVE, COPY, ROTATE, MIRROR, STRETCH and ARRAY carry the
  widths, SCALE scales them, TRIM / BREAK / EXTEND / FILLET / CHAMFER / OFFSET hand them to
  what they make (a taper keeps its slope), JOIN keeps each source's and EXPLODE drops
  them with AutoCAD's notice. LIST reports them, the Properties palette has **Global
  width**, **Elevation** and **Thickness** rows and MATCHPROP's Polyline setting copies
  the width. Inside a block a wide polyline is filled where the block is inserted.
- **FILL / FILLMODE** -- wide polylines are outlined and hatches hidden when it is off;
  saved with the drawing.
- **RECTANG** `[Chamfer/Elevation/Fillet/Thickness/Width]` (#36) -- Width draws the
  rectangle as a wide polyline; Elevation and Thickness are kept on the polyline and saved
  (DXF 38 / 39). All three stay in force for later rectangles and appear in `Current
  rectangle modes:`.
- **PEDIT Width** and the vertex editor's **Width** (#52) -- one width for every segment,
  or a starting and an ending width for the segment leaving a vertex. Reverse turns a
  taper round with its segment; inserting or deleting a vertex keeps the widths in step.
- **Dynamic Input on PLINE** -- the length and angle fields LINE has, measured from the
  last vertex, on every next-point pick.
- DONUT diameters can be shown by two points.

- **Object snaps for one pick** (#66) -- at any prompt that asks for a point, `END`, `MID`,
  `CEN`, `GCEN`, `NOD`, `QUA`, `INT`, `EXT`, `INS`, `PER`, `TAN`, `NEA`, `APP` or `PAR`
  typed instead of the point snaps that pick only, whatever the running snaps are, and
  `NON` switches them off for it. The prompt shows the mode (`_end of`); a pick with no
  such point under the cursor is refused and asked again. **Shift + right-click** opens
  the object snap menu.
- **FROM**, **M2P** / **MTP**, **TT** and **TK** -- a point at an offset from a base
  point, the middle of two points, a temporary tracking point the cursor locks onto
  (horizontally and vertically), and a chain of orthogonal moves.
- **Extension** object snap (`EXT`) -- the end of a line, an arc or an open polyline is
  acquired by passing the cursor over it; the snap then runs along the line carried on
  past it (or round the arc's circle), with a dashed path from the end, and finds the
  crossing of two acquired lines.
- **OSMODE**; `-OSNAP` offers the modes in force as its default.
- **OFFSET** (#50) offsets construction lines and rays (to one of the same kind), and
  ellipses, elliptical arcs and splines (to a spline a constant distance away, as AutoCAD
  does). The offset a click would make follows the cursor at the side prompt, through
  the through point with Through. **OFFSETGAPTYPE** 1 and 2 round or bevel the gaps an
  offset opens at the outside corners of a polyline.

- **Polar tracking as AutoCAD has it** (#64) -- alignment paths at the polar angles from
  the last point, a cursor that locks onto a path once it is within the aperture of it,
  the dashed tracking line and the tooltip (`Polar: 12.3456 < 45°`). The increment angle
  is chosen from the POLAR dropdown (90, 45, 30, 22.5, 18, 15, 10, 5) or `POLARANG`;
  `POLARADDANG` adds single angles and `POLARMODE` measures from the last segment.
  **PolarSnap** (`SNAPTYPE` 1, `POLARDIST`) steps along the path.
- **Object snap tracking** (F11, OTRACK) -- a point the cursor rests on is acquired; the
  cursor then tracks along the paths through it, onto the crossing of two of them or of
  one and a polar path. `AUTOSNAP` switches the two tracking modes.
- **Temporary override keys** while a command asks for a point: Shift (ORTHO the other
  way), Shift + A (OSNAP), Shift + X (POLAR), Shift + Q (OTRACK), Shift + D (nothing at
  all), Shift + E / V / C (Endpoint, Midpoint or Center alone). `TEMPOVERRIDES` 0
  switches them off.

- **TEXT as AutoCAD has it** (#42) -- `[Justify/Style]` with the fifteen justifications
  (`Left Center Right Align Middle Fit TL TC TR ML MC MR BL BC BR`; Align and Fit run the
  text between two points), the height and the rotation given as a value or a point and
  remembered, and line after line of text: each Enter starts the next line under the
  last, an empty line ends the command. The line is drawn on the canvas where it will
  stand while it is typed.
- **JUSTIFYTEXT** (the justification changes, the text stays where it is), **SCALETEXT**
  (each text about a point of its own; a height, a factor or Reference, or another
  text's height) and **TXT2MTXT**.
- **TEXTEDIT** asks for one object after another (`[Undo/Mode]`, `TEXTEDITMODE`).
- **DIMSTYLE** -- the Dimension Style Manager: the drawing's dimension styles (all, or those
  in use), a live **preview** of the selected one -- a sample part dimensioned with it, drawn
  by the same dimension code as the drawing -- and its description; **Set Current**, **New**,
  **Modify**, **Rename** and **Delete** (also on the list's right-click menu). A style opens
  on AutoCAD's tabs -- Lines, Symbols and Arrows, Text, Fit, Primary Units -- loaded with its
  own values, the preview beside them following every change: text height and colour,
  arrowheads (leaders take theirs from the style too), decimal places, the decimal
  separator, leading and trailing zero suppression, extension lines, lineweight and colours.
  New dimensions, leaders and GD&T frames are drawn in the current style, which is saved
  with the drawing (and as DXF `$DIMSTYLE`). **-DIMSTYLE** does the same at the command
  line (`[Save/Restore/STatus/?]`), and the dimension variables -- `DIMTXT`, `DIMASZ`,
  `DIMBLK`, `DIMDEC`, `DIMDSEP`, `DIMZIN`, `DIMEXO`, `DIMEXE`, `DIMTAD`, `DIMATFIT`,
  `DIMTMOVE`, `DIMLWD`, `DIMCLRD`, `DIMCLRE`, `DIMCLRT` -- set the current style's values
  one by one, so a script can set up a drawing's dimensions at once.
- **Dimension text moves as AutoCAD moves it.** Drag a linear or aligned dimension's text
  and its dimension line comes with it: the text slides along the line, between the
  extension lines or out beside them, and the line extends under it. Radius and diameter
  text stands where the dimension is placed -- outside the circle on a leader with a short
  landing and a centre mark at the centre, inside it on the line, which breaks around the
  text -- and dragging it swings the leader round the circle. Angular text slides along its
  arc, which follows it out and grows to reach it. A style's **Fit** tab chooses what moved text does (`DIMTMOVE`): take
  its dimension line along (the default), or move alone, with a leader back to the line or
  without one.
- **DIMLINEAR as AutoCAD has it** (#56) -- `<select object>` (Enter, then a line, a
  polyline segment, an arc or a circle) and `[Mtext/Text/Angle/Horizontal/Vertical/Rotated]`;
  DIMALIGNED takes `<select object>` and `[Mtext/Text/Angle]`. The text typed at Text
  stands for the value, `<>` for the measurement. DIMRADIUS, DIMDIAMETER, DIMJOGGED,
  DIMORDINATE and DIMARC take Mtext / Text too.
- **DIMANGULAR as AutoCAD has it** (#56) -- `Select arc, circle, line, or <specify
  vertex>:` (an arc's own angle, a circle's between two points, three points with Enter)
  and `[Mtext/Text/Angle/Quadrant]`: the dimension arc goes where it is clicked, in the
  angle that point stands in -- one of the four two lines make, or the rest of the turn,
  so reflex angles can be dimensioned -- with extension lines out to it; Quadrant picks
  the angle apart from the arc's place. The arc has a grip for its radius.
- **`--check` checks the text** (#80) -- besides reading the drawing, it reports every
  text whose letters overlap another text's, reach outside the frame (`--window`, or
  the drawing's largest rectangle) or use a character the font has no glyph for, and
  with `--lines` every text a line crosses. `--json` prints the report for a program;
  the exit code is 4 when there is a problem. See docs/CLI.md.
- The stroke font draws the em dash, the multiplication sign, omega (and the ohm sign)
  and the micro sign (and mu): "40 × 30 mm", "750 Ω", "35 µm" (#79).

### Fixed
- DIMLINEAR chose horizontal or vertical from the axis its two points differ most on, so
  a vertical dimension of a mostly horizontal pair could not be drawn (#56). As in
  AutoCAD, where the dimension line is placed decides now -- above or below the points
  it measures across, beside them up -- and the preview turns with the cursor. The angle
  is kept with the dimension (`.musa`, DXF 50), so grip edits and DIMCONTINUE /
  DIMBASELINE keep it. A horizontal dimension of a mostly vertical pair in a DXF from
  elsewhere was read as vertical.
- ROTATE and MIRROR (and ALIGN and polar ARRAY with them) left a linear dimension's
  line and an arc length dimension's arc where they were while the points moved: a
  rotated DIMARC dimensioned the wrong part of its arc. Both turn with the dimension now.
- DIMANGULAR threw away the click that placed the arc and always dimensioned the smaller
  angle at a fixed distance.
- The Dimension Style button's form edited Standard only and opened on the default values
  rather than the style's own, so pressing OK put back whatever had been changed.
- A dimension's text dragged away from its line hung on a diagonal leader, and a radius or
  diameter dimension's text stayed at the circle wherever the dimension had been placed.
- A selected or hovered dimension was highlighted with lines it does not have, joining its
  separate pieces: a radius dimension showed one from the centre to the circle.
- A centred or right-justified text was bounded, picked and given its edit box as if it
  were left-justified, and one read from a DXF was placed on its first point instead of
  the point it is justified on. Drawing, bounds, picking, grips and the edit box share
  one layout now, and DXF text carries 72 / 73, 11 / 21 and 41 both ways.
- OFFSET with Layer = Source put the offset of a line, an arc or a circle on the current
  layer with the current colour and linetype. It takes the source's properties, linetype
  scale included.
- The Hatch Editor and Text Editor tabs showed nothing of the selected object: the
  pattern read SOLID and Scale, Angle and Height stayed empty. They show its pattern,
  scale, angle, font and height, and are blank when the selection's values differ.
- The Properties palette wrote lengths and coordinates past four digits with an exponent
  (a 10850 mm wall read `1.085e+04`) and dropped their decimals. They read in full now.
- The POLAR button's dropdown arrow was drawn as a black box while POLAR was off.
- The tracking tooltip was drawn with the digit font of the Dynamic Input fields and read
  `P 2600.0000 90` instead of `Polar: 2600.0000 < 90°`.

### Changed
- The frame-rate readout in the drawing area and the frame rate and build date in the title
  bar are off by default; **Options > Show performance overlay** brings them back. The
  build date stays in **About**.
- POLAR no longer turns every cursor position to the nearest 45 degrees: it takes the
  cursor only near a polar path, and the increment starts at 90 degrees, AutoCAD's
  default. Pick 45 from the POLAR dropdown for the angles it had.
- The **Centroid** object snap takes AutoCAD's name and keyword: **Geometric Center**,
  `GCEN`.
- The running object snaps start as AutoCAD's default set -- Endpoint, Center,
  Intersection and Extension (OSMODE 4133). The others are a click away in the OSNAP
  dropdown, or typed for one pick.
- A polyline's arc segments snap at the middle of the arc (it was the middle of the
  chord) and at the arc's centre.
- **DONUT** makes what AutoCAD makes: a closed polyline of two half-circle arcs on the
  mean diameter, as wide as the ring is thick (it was a two-loop solid hatch). It can be
  edited, offset and exploded as a polyline, and FILLMODE applies to it.
- The native format is version 38: `POLYLINE` records may end with `W` and two widths per
  vertex and `Z` with the elevation and thickness; a `FILLMODE` record; `TEXT` and
  `ATTDEF` records may carry the alignment point and the text's own width factor;
  `DIMSTYLE` records the decimal separator, zero suppression and where moved text goes;
  a `CURDIMSTYLE` record. Older files open unchanged.
- TEXT no longer ends after one line (scripts and macros add an empty line to end it).
- DXF: LWPOLYLINE writes and reads the constant width (43), the per-vertex widths (40 /
  41), the elevation (38) and the thickness (39); the legacy POLYLINE / VERTEX form's
  widths are read as well.

### Fixed
- The ODA File Converter download (DWG Setup) failed with "server replied: Not Found": the
  Open Design Alliance renamed its files (no release number in the name any more) and the
  built-in name pointed at the old one. The page's names are read either way now, the link
  without a number is followed to the current build, and its version is taken from where
  the file server sends the download.

## 0.5.0 - 2026-09-26

### Fixed
- FILLET and CHAMFER rebuilt the trimmed lines, the arc, the bevel and the polyline without
  their properties, so the results landed on the current layer with default colour and
  linetype. They keep the objects' layer, colour, linetype and linetype scale; the arc or
  bevel takes the objects' layer when both share it.
- Windows: the engine's command dispatcher no longer compiled with MSVC once its `else if`
  chain passed the compiler's block-nesting limit (C1061); the branches are independent
  now, with the same behaviour. The portable `parse_double` fallback (the shim self-test)
  uses the MSVC CRT's spelling of the per-call locale API, so the `dev` preset builds
  there too.

### Added
- **AutoCAD's selection conventions** (#46) -- every edit command now starts at `Select
  objects:` when nothing is selected (MOVE, COPY, MIRROR, ROTATE, SCALE, ALIGN, ARRAY,
  ERASE, EXPLODE, STRETCH, MATCHPROP's destinations, ISOLATEOBJECTS, SELECT), gathering
  picks, windows, crossings and lassos until Enter or right-click, with the keywords
  Window, Crossing, BOX, ALL, Fence, WPolygon, CPolygon, Group, Last, Previous, Add,
  Remove, Multiple, Undo, AUto and SIngle and AutoCAD's "N found" echoes. Shift + click
  takes a selected object out (PICKADD), an empty click starts a click-click box
  (PICKAUTO), press-and-drag draws a lasso with Space cycling window / crossing / fence
  (PICKDRAG), the box or lasso tints blue or green and highlights what it would select
  (SELECTIONPREVIEW), a pick over several objects offers the list (SELECTIONCYCLING,
  Ctrl+W), Ctrl+A selects all. New commands: SELECT, SELECTSIMILAR (with
  SELECTSIMILARMODE), QSELECT and FILTER (the Quick Select dialog), ISOLATEOBJECTS /
  HIDEOBJECTS / UNISOLATEOBJECTS, and PICKBOX, PICKFIRST, PICKADD, PICKAUTO, PICKDRAG,
  HIGHLIGHT, SELECTIONPREVIEW, SELECTIONCYCLING as system variables. The idle right-click
  menu carries Repeat, Recent Input, Clipboard, Isolate, Erase, Select Similar, Quick
  Select, Deselect All, Undo / Redo and Properties. The ribbon's Move, Copy, Mirror,
  Rotate, Scale and Array stay enabled, as AutoCAD's do.
- **ERASE, OOPS, per-pick Undo, MATCHPROP by window, GROUP options, PURGE** (#53) -- ERASE
  gathers a set (a pre-selection goes at once) and OOPS brings the last erased set back
  without undoing later work; TRIM and EXTEND make every pick its own undo step and offer
  Undo; MATCHPROP's destinations are a `Select objects:` step (a window or crossing
  applies to everything it catches), with AutoCAD's full Property Settings list and the
  `Current active settings:` line; GROUP `?` lists the groups, `-GROUP` has ?, Order, Add,
  Remove, Explode, REName, Selectable and Create, GROUPEDIT edits by pick or name, Ctrl+H
  toggles group selection and PICKSTYLE takes 0 to 3; PURGE is a dialog (categories,
  names, Confirm each item, zero-length geometry, empty text objects) and -PURGE asks the
  type, the names with wild cards and Verify each name.
- **UNITS as a dialog, -UNITS as AutoCAD's numbered prompts, INSUNITS, the linetype-scale
  variables** (#67) -- the Drawing Units dialog with length and angle types and
  precisions, clockwise, the insertion scale, a sample output and Direction Control;
  -UNITS prints the format tables and asks `Enter choice, 1 to 5 <2>:` and the fraction
  denominator; INSUNITS is kept with the drawing (native and DXF); LTSCALE shows the
  current value as its default and says `Regenerating model.`; CELTSCALE sets the linetype
  scale new objects take; PSLTSCALE scales linetypes seen through layout viewports by the
  viewport scale; MSLTSCALE is recorded.
- **The inquiry commands as AutoCAD has them** (#63) -- AREA asks `Specify first corner
  point or [Object/Add area/Subtract area] <Object>:` and measures picked points with
  `[Arc/Length/Undo]` and `[Arc/Length/Undo/Total] <Total>` (arcs tangent to the last
  segment or through a Second pt), keeps Add and Subtract running totals, and reports an
  open object as if closed plus its length; DIST has `[Multiple points]` with a running
  total and the full readout (Angle from XY Plane, Delta Z); ID reports Z; LIST takes a
  `Select objects:` set and prints AutoCAD's block per object (kind, layer, space, handle,
  colour, linetype, lineweight, the geometry, area and perimeter). New: MEASUREGEOM (MEA)
  with Distance, Radius, Angle, ARea, Volume, Quick and Mode; MASSPROP (area, perimeter,
  bounding box, centroid, moments and product of inertia, radii of gyration, principal
  moments); TIME with the creation, last-saved and total editing times kept in the drawing
  and the elapsed timer's Display/ON/OFF/Reset; STATUS; CAL and QUICKCALC (a calculator
  palette with a number pad, scientific functions, unit conversion and paste to the command
  line); DWGPROPS (General, Summary, Statistics, Custom), saved with the drawing.
- Enter at a point prompt that has no default asks again instead of complaining (#38).
- **The ribbon laid out as AutoCAD's** -- the Drafting & Annotation tabs (Home, Insert,
  Annotate, Parametric, View, Manage, Output), their panels and groupings: large tools with
  stacked small ones, drop-downs under the labels (Circle ▾ with its six methods, Arc ▾ with
  its eleven, Linear ▾ with the dimension kinds, Zoom ▾ …), slide-outs behind the panel
  titles ("Draw ▾"), dialog launchers, and the file operations in the application menu on
  the Musa mark. The buttons take AutoCAD's two split shapes: a large one runs its command
  from the icon and opens its menu from the label, with the chevron under it; a small one
  keeps the chevron at its right. Home's stacked tools (Rectangle, Ellipse, Hatch; Trim,
  Fillet, Array; the layer, block, group, utility and clipboard tools) show as bare icons
  with their names in the tooltips, as AutoCAD lays them out, so the whole Home tab fits
  a 1500 px window. The Properties panel gains the colour, linetype and lineweight
  controls, which edit the selection or, with nothing selected, set what new objects are
  drawn with (the current entity properties). Tools Musa CAD lacks stand in AutoCAD's
  place as disabled buttons whose tooltips say so; the collapse behaviour and the
  contextual tabs are unchanged. The application button and the Quick Access Toolbar sit
  at the left of the strip.
- **Download ODA File Converter** -- DWG Setup (and the message shown when a DWG has no
  converter) can fetch the free converter from the Open Design Alliance into Musa CAD's
  own data directory, after you accept its terms, and set it up; "Remove downloaded"
  deletes it. Linux, Windows and macOS builds are supported; the Flatpak downloads too and
  runs it through the portal under Wayland.
- **ARC construction methods** (#34) -- `[Center]` at the first prompt and `[Center/End]` at
  the second: start-centre-end / angle / chord length, start-end-centre / angle / direction /
  radius, the centre first, and **Continue** (Enter starts tangent from the last line or arc).
  Holding **Ctrl** at a pick draws the other way round, as AutoCAD's prompts say; the rubber
  band shows the arc the click will make.
- **ALIGN pairs** (#52) -- one pair (Enter at the second source point) moves the objects;
  after two pairs `Specify third source point or <continue>:`; a rubber line runs from each
  source point to its destination.
- **MIRROR keeps text readable** (#52) -- as AutoCAD's default `MIRRTEXT` 0 does: a mirrored
  text lands in the reflected place, turned round and re-justified so it still reads the
  right way; `MIRRTEXT 1` reflects it. **BREAK** takes `@` for a single break point and
  **BREAKATPOINT** asks `Specify break point:` after the selection.
- **POLYGON and XLINE details** (#39) -- POLYGON remembers the side count (POLYSIDES) and
  the Inscribed / Circumscribed choice, limits the sides to 3..1024, stands a typed radius
  on a flat bottom edge, and shows the polygon while an edge is picked; XLINE gains
  `[Offset]` (a distance or Through, along a line, construction line, ray or polyline
  segment), `Enter angle of xline (0) or [Reference]:`, more bisectors from one vertex, and
  XLINE and RAY rubber-band the line the click would make.
- **OFFSET options** (#50) -- `[Through/Erase/Layer]` at the distance prompt (a value, two
  points, or Through), the last distance as the default, `[Exit/Undo]` and
  `[Exit/Multiple/Undo]` while offsetting (Multiple steps out from the offset just made),
  one undo step per offset, and the settings echoed at the start and kept for the session.
- **MOVE and COPY options** (#47) -- `[Displacement]` with the last vector as the default,
  Enter at the second point using the first point as the displacement, COPY's `[mOde]`
  (Single / Multiple), `[Array]` with `[Fit]`, `[Undo]` and `[Exit]`, and one undo step per
  copy.
- **FILLET and CHAMFER as AutoCAD runs them** (#49) -- the objects are selected first and
  the settings are options: `[Undo/Polyline/Radius/Trim/Multiple]` and
  `[Undo/Polyline/Distance/Angle/Trim/mEthod/Multiple]`, with the current settings echoed at
  the start and remembered for the session. **Multiple** repeats with one undo step per
  corner, **Undo** takes the last one back, **Trim / No trim** decides whether the objects are
  trimmed or only the arc / bevel is added, **Polyline** treats every corner of a polyline,
  and **Shift** at the second pick makes a sharp corner.
- **PLINE Arc mode** (#37, the geometry) -- `[Arc/Close/Length/Undo]` in line mode and
  `[Angle/CEnter/CLose/Direction/Line/Radius/Second pt/Undo]` in arc mode, each sub-step as
  AutoCAD prompts it: an arc is tangent to the previous segment unless a direction, centre,
  radius or second point says otherwise, Ctrl bends it the other way, CLose returns to the
  start with an arc, and Length continues along the last segment. The band shows the arc the
  click will make. Width and Halfwidth wait on polyline widths.
- **RECTANG details** (#36, the parts that need no polyline width) -- `Specify other corner
  point or [Area/Dimensions/Rotation]:`; the length, width, area and rotation are remembered
  as the next defaults (the rotation stays in force, as in AutoCAD); `Specify rotation
  angle or [Pick points]`; `Current rectangle modes: Fillet=…` at the start; the Area option
  means the finished shape's area, corner cut-outs included; the rubber band shows the
  rounded or chamfered corners. Width, Elevation and Thickness wait on #37.
- **Direct distance entry** -- at any point prompt a bare number is a distance along the
  cursor's direction from the last point (`10` + Enter), with ortho and polar applied; a
  bare `@` is the last point.
- **LINE Close and Continue** -- `[Close/Undo]` once two segments exist; Enter at the first
  prompt continues from the last line or arc (tangent to an arc, asking a length).
- **CIRCLE construction methods** (#35) -- `[3P/2P/Ttr (tan tan radius)]` at the first
  prompt, plus `TTT` (tangent to three objects); the tangent circles are solved against
  lines, circles, arcs, construction lines and polyline segments, on the branch nearest the
  picks ("Circle does not exist." otherwise). The last radius is the next default; a pick
  at the diameter prompt is the diameter (it used to be doubled); the rubber band and the
  Dynamic Input field follow the chosen method.
- **ROTATE and SCALE bands** -- the selection is previewed by the engine while you drag:
  every kind (text, hatches, dimensions, blocks) at the current zoom, exactly where the
  click will put it; the live angle or factor shows at the cursor in the drawing's units,
  and typing replaces it. The factor follows AutoCAD's rule: the cursor's distance from
  the base point in drawing units.
- **ROTATE and SCALE Reference** as AutoCAD words it: the reference by a value or two
  points, then `Specify the new angle or [Points] <0>:` / `Specify new length or [Points]
  <1.0000>:` with the value, a point from the base, or two points; `Specify scale factor
  or [Copy/Reference]:` offers both options from the start.
- **Tiled model-space viewports** (#33) -- `VPORTS` splits the window into viewports that
  each pan and zoom on their own (2, 3, 4, SIngle, Join, and Save / Restore / Delete / `?`
  for named configurations); the View tab's Viewport Configuration list applies a standard
  layout. Click a viewport to make it current. Saved in the drawing (format v35) and as the
  DXF `VPORT` table.
- **Attribute dialogs** (#25) — `EATTEDIT` (or a double-click on a block reference) edits a
  reference's attribute values in the Enhanced Attribute Editor; `BATTMAN` edits, reorders
  and removes a block's attribute definitions and syncs every reference by tag. The Insert
  tab gains real Block and Block Definition panels.
- **Per-viewport layer freezing** (#26) — `VPLAYER` freezes and thaws layers in the current,
  all or a picked viewport (Reset, Newfrz, Vpvisdflt, `?`); the Layer Properties Manager
  gains "New VP Freeze" and, while you are in a viewport, "VP Freeze" columns. The lists
  are saved in the drawing (format v34) and travel through DXF (`VIEWPORT` 331, `LAYER` flag 2).

- **DWG inside the Flatpak** (#4) -- DWG Setup gains "Use a converter installed on the host":
  after a one-time `flatpak override --user --talk-name=org.freedesktop.Flatpak
  org.musacad.MusaCAD`, the sandboxed app finds and runs the ODA File Converter or
  LibreDWG installed on your system. The default stays sandboxed, and the app now explains
  the situation instead of only reporting "no converter".
- **macOS** (#2) -- the tag workflow now builds `MusaCAD.app` on an Apple Silicon runner and
  attaches `MusaCAD-<ver>-arm64.dmg` to the release. The command line works there; the
  viewport needs OpenGL 4.5, which macOS does not provide, and the app now says so at startup
  (on any system whose driver falls short) instead of opening a blank window.
- The Flatpak app id is `org.musacad.MusaCAD`, the reverse of the project's domain
  (musacad.org); a locally installed `com.musacad.MusaCAD` is a different app to Flatpak and
  can be uninstalled. The Flatpak builds on the KDE 6.11 runtime.
- **Flathub** (#1) -- the submission is prepared (`packaging/flatpak/flathub/`: the manifest,
  a helper that stages the pull request for you, and a draft of its body), and every release
  tag now opens the update pull request on Flathub through a workflow, with Flathub's own
  checker as the second path.

### Changed
- The tree builds with Apple's libc++: number parsing no longer depends on floating-point
  `std::from_chars` (and is locale-safe everywhere), and the engine's threads use a small
  `jthread` shim where the standard library has none.

### Fixed
- MSVC builds warnings-as-errors again (#5); the Flatpak builds with the KDE 6.11 SDK's GCC 15.

## v0.4.0 — sheets and symbols

Full notes: [`docs/release-notes/v0.4.0.md`](docs/release-notes/v0.4.0.md). Linux AppImage,
Flatpak and, after verification on real hardware (#6), the Windows installer.

Everything below is in the per-command table in
[`docs/COMMANDS.md`](docs/COMMANDS.md); the roadmap in
[`docs/ROADMAP.md`](docs/ROADMAP.md) shows what is still open.

### Added
- **Editing through viewports** (#26) — `MSPACE` (or a double-click inside a viewport) edits
  the model at the viewport's scale; `PSPACE` returns to the sheet and the view you left
  becomes the viewport's view.
- **External references** (#25) — `XREF` attaches a `.musa` or `.dxf` as a block that follows
  its file (Detach, Reload, `?`); xrefs are re-read whenever the drawing opens.
- **Polygonal image clips** (#10) — `IMAGECLIP` New boundary > Polygonal.
- **DXF fidelity** (#31, #10) — every record carries a handle, with `$HANDSEED`, the
  `BLOCK_RECORD` table and BLOCKS before ENTITIES; raster images travel as `IMAGE` /
  `IMAGEDEF` with the classes and dictionary AutoCAD expects (an embedded image is written
  beside the DXF).
- **Layouts, paper space and viewports** (#26) — a layout table with page setups, paper-space
  entities per layout (only the active space is drawn, picked and edited), the sheet drawn
  under a layout, layout tabs (click to switch, right-click for New / Rename / Delete),
  `LAYOUT` / `MODEL` / `PSPACE`, `PLOT` of a layout at 1:1, and `MVIEW` viewports that show
  model space at a scale (two corners or Fit; ON / OFF / Scale / Center; corner grips).
  `MSPACE` (editing model space through a viewport) is not there yet.
- **Raster images on screen** (#10) — placed images draw in the viewport (a textured-quad
  pipeline with a per-definition texture cache); `IMAGEATTACH` (embedded or referenced from
  the drawing's folder, 8 MB embed limit), `IMAGECLIP` (rectangular), `IMAGEFRAME`.
- **Polyline grips** (#32) — a midpoint grip per segment (drag moves a straight segment or
  reshapes an arc), and a right-click grip menu: Add Vertex, Remove Vertex, Convert to Arc,
  Convert to Line.
- **Release publishing** (#3) — pushing a `v*` tag now creates the GitHub release and attaches
  the AppImage and the Windows installer from the tag builds.
- **Draw primitives** (#23) — `SPLINE` (fit and control-vertex methods), `ELLIPSE` (centre,
  axis-end, rotation, elliptical arcs), `POLYGON`, `POINT`, `XLINE` / `RAY` construction
  lines, `DONUT`, `REVCLOUD`, and the `RECTANGLE` first-corner options (Chamfer / Fillet /
  Width / Dimensions / Area / Rotation).
- **Modify commands** (#27) — `BREAK`, `LENGTHEN`, `ALIGN`, `DIVIDE` / `MEASURE`, `PEDIT`
  (Close / Open / Join / Edit vertex / Spline / Decurve / Reverse / Undo), and `TRIM` /
  `EXTEND` / `FILLET` where the modified object is an arc, circle or polyline.
- **Dimension types** (#28) — `DIMORDINATE`, `DIMJOGGED`, `DIMARC`.
- **Text styles** (#29) — the `STYLE` table (font, height, width factor, oblique), a current
  style, a style picker in the properties palette, native and DXF `STYLE` both ways.
- **Housekeeping and inquiry** (#30) — `UNITS` (formats and precision, used by the readout
  and by `DIST` / `ID` / `AREA` / `LIST`), `PURGE`, `AUDIT`.
- **Blocks** (#25) — `BLOCK` / `INSERT` / `WBLOCK` / `EXPLODE` / `REGEN`; **block
  attributes** (`ATTDEF`, `INSERT` value prompts, `ATTDISP`, `ATTEDIT`); **in-place editing**
  (`REFEDIT` / `REFSET` / `REFCLOSE`).
- **Views, groups, masks, fields** (#33) — named views (`VIEW`), `GROUP` / `UNGROUP` /
  `PICKSTYLE`, `WIPEOUT` (with `WIPEOUTFRAME`), `FIELD` (date, time, file name, login), and
  `HATCH` gradient fills.
- **Snapping and input** (#32) — Insertion, Apparent intersection and Parallel snaps, the
  `OSNAP` settings dialog and `-OSNAP`, `ROTATE` / `SCALE` Copy and Reference options with
  value dialogs and a live ghost, editable geometry fields in the properties palette, and
  GD&T frame cell editing.
- **Interop** (#31) — DXF `TOLERANCE` (GD&T) both ways, DXF `SPLINE` import, the legacy
  `POLYLINE` / `VERTEX` / `SEQEND` form, `ATTDEF` and `INSERT` + `ATTRIB` both ways, and the
  gradient-hatch block.

### Changed
- Plot: fills are drawn as one path per colour, so hatches no longer show hairline seams
  between triangles; a `WIPEOUT` masks on paper as it does on screen.
- The `STRETCH` base-point prompt no longer lags the cursor.

### Fixed
- Undoing an edit twice in a row could leave a duplicate object (stale handles in the
  undo history after a re-creation).
- Opening a drawing into a new tab lost the Standard text style and could crash text
  layout.
- **Windows** (#6, verified on real hardware):
  - The MSVC build compiles again (`localtime_r`, a missing `<algorithm>`, `M_PI`), and
    the `dev` preset (Debug + AddressSanitizer + tests) builds and runs with MSVC
    (`/bigobj`; the Qt DLLs are put on PATH for test discovery, CTest and `cli_check`).
  - No console window behind the application any more: `musacad_app.exe` is a windowed
    program. `musacad.exe` is a new console front-end for scripts that waits and returns
    the documented exit codes, and both are in the installer (see docs/CLI.md).
  - Drawings under a folder with a non-ASCII name (accented or Indic characters) open,
    save and plot; the executable now runs with a UTF-8 code page.
  - `FIELD` `%<Login>%` is filled from `USERNAME`; the developer hooks write to the temp
    directory instead of `/tmp`; the self-test's DWG round trip runs on Windows.
  - ODA File Converter is auto-detected in its `Program Files\ODA` folder, where its
    installer puts it without touching PATH.
  - The Qt-free libraries are compiled with `/utf-8`, so their non-ASCII literals no
    longer depend on the build machine's code page.
  - `.gitattributes` keeps a Windows checkout at LF like the repository.
  - Installer: `--plot` works from the installed copy (the offscreen Qt plugin is
    bundled; a missing plugin can no longer hang a script on a message box), the
    Start-menu entry is created for all users, "Run Musa CAD" on the finish page starts
    the program as the normal user, and the Visual C++ redistributable it ships is
    actually installed.
  - The on-canvas command entry and its suggestion list drew an empty box: the face
    for them was the first font in the system list, which on Windows is a raster font
    without outlines. The platform's UI font is used now, and a face without outlines
    is never picked.
  - Raster images: on Intel graphics only the first image of a frame drew (the driver
    renames a vertex buffer that is refilled while a draw is pending). The images of a
    frame are now uploaded once and drawn from their offsets.
  - The `dev` preset's test build compiles with MSVC's debug STL (the `ImageInstance`
    size ceiling is written in terms of the vector header size).
- Running a developer hook (self-test, UI dump, smoke run, screenshot captures) no
  longer overwrites the saved Dynamic Input preference, so a first real launch after
  one comes up with DYN on as intended.

### Compatibility
Native format **v33**. Files from v0.3.0 (v20) open unchanged; files saved by this build
carry the new tables and entities and need this build or newer.

---

## v0.3.0 — editing and inquiry

Full notes: [`docs/release-notes/v0.3.0.md`](docs/release-notes/v0.3.0.md). **Linux only.**

### Added
- **STRETCH** (#24) — crossing-window vertex move; a dimension whose definition points are
  enclosed re-measures.
- **Inquiry commands** (#30, partial) — `DIST`, `ID`, `AREA`, `LIST`. `PURGE`, `AUDIT` and
  `UNITS` remain.
- **DIMCONTINUE / DIMBASELINE** (#28, partial) — chain or stack dimensions from the previous
  one. DIMORDINATE, DIMJOGGED and DIMARC remain.

### Fixed
- The **AppImage did not bundle Qt's `offscreen` platform plugin**, so `musacad --plot`
  failed inside the packaged artifact (exit 127) while the desktop launch worked.

### Compatibility
Native format unchanged at **v20** — nothing here adds stored state, so v0.2.0 and v0.3.0
files are interchangeable.

---

## v0.2.0 — the annotation release

Full notes: [`docs/release-notes/v0.2.0.md`](docs/release-notes/v0.2.0.md). **Linux only**;
the Windows installer is built and verified separately on real hardware (#6).

### Added
- **Dimension tolerances, fit classes, prefixes and the basic box** (#7) — symmetric,
  limits (stacked), basic (boxed) and reference modes. The measured value is still computed
  from the definition points and can never be authored.
- **Dimension text override** (#20) — AutoCAD's `<>` field: `<> H7` tracks the geometry;
  an override without `<>` replaces the value, shown explicitly rather than silently.
- **Dimension text position** (#21) — a grip on the text of every dimension type, a
  connector leader when the label leaves its dimension line, and "home text" in the
  Properties palette.
- **ISO 129-1 narrow-dimension fallback** (#12) — the value moves outside and the
  arrowheads flip inward when they no longer fit, decided independently for text and arrows.
- **GD&T** (#8) — feature control frames and datum feature symbols sharing DIMSTYLE, so
  GD&T annotation matches the drawing's dimensions automatically. `TOLERANCE`, `DATUM`.
- **26 drafting symbols in the stroke font** (#9) — hole callouts, the GD&T characteristic
  set, material-condition modifiers, feature-form symbols; reachable via `%%b`/`%%h`/`%%v`
  and the general `\U+XXXX` escape.
- **TABLE entity + TABLESTYLE** (#22) — BOMs, revision blocks, hole schedules; merged
  cells, per-cell alignment, style-driven text heights. `TABLE`/`TB`.
- **Command line** (#11) — `musacad <drawing>`, `--check`, and headless `--plot` with
  paper/orientation/scale/window options. Exit codes 0/1/2/3. See `docs/CLI.md`.
- **Raster IMAGE entity** (#10, **partial**) — external or base64-embedded payloads;
  selectable, movable and plotted. Viewport display, IMAGEATTACH/IMAGECLIP and DXF deferred.
- `docs/ROADMAP.md` — a grouped survey of what is not yet implemented (issues #20–#33).

### Fixed
- **Plotted text ignored its lineweight** (#19). **Behaviour change:** text now prints at
  its resolved weight instead of a hairline; on-screen appearance is unchanged.
- A **hatch loaded from a file was never spatially indexed**, so it could not be picked,
  hovered, window-selected or erased.
- **Fifteen printable ASCII characters had no glyph**, so e.g. `50% FULL` plotted as
  `50 FULL`.
- The **basic-dimension frame** drew its lower edge on the dimension line.

### Compatibility
Native format **v20** (was v14); every older version still loads, each with a regression
test. Files written by v0.2.0 cannot be opened by v0.1.0. GD&T, tables and images are
native-only — the DXF gaps are stated, not faked.

---

## v0.1.0 — first public preview

An **honest, early v0.1.0**: a capable AutoCAD-style 2D drafting application built on a
multi-threaded, GPU-accelerated core — useful for real 2D work, but young. Not "stable" or
"feature-complete." Licensed under **LGPL-3.0-or-later** (see [`LICENSE`](LICENSE)).

### What Musa CAD does
- **Draw:** line, polyline (with per-vertex arc bulges), circle, arc, rectangle.
- **Modify:** erase, move, copy, mirror, offset, rotate, scale, array (rectangular + polar),
  trim, extend, fillet (incl. polyline-corner arcs), chamfer.
- **Precision:** object snaps (OSNAP), ortho/polar tracking, grid, and **grip** direct
  manipulation; dynamic input (DYN) mirroring the command line.
- **Layers & properties:** layer manager (on/freeze/lock, colour/linetype/lineweight,
  ByLayer), current-layer control, and a context-sensitive **Properties palette**.
- **Annotation:** single-line TEXT, paragraph **MTEXT**, **QLEADER**; dimensions
  (linear, aligned, radius, diameter, angular, and a smart `DIM`) with editable dimension
  styles and per-dimension overrides; **TrueType/OpenType fonts** plus SHX-name → stroke/TTF
  substitution.
- **Blocks:** block definitions + `INSERT` references, including nested blocks.
- **Files:** native `.musa` format (round-trips every entity family); **DXF import/export**;
  **DWG import/export** via an external converter (see below); **SPLINE** and **ELLIPSE** now
  import from DXF/DWG (de Boor NURBS evaluation).
- **Plot:** vector **PDF** output and physical **printer** support — paper/orientation/area
  (Display/Extents/Window)/scale/lineweights/CTB plot styles (None/Mono/Grayscale)/copies,
  with saved page setups persisted in the drawing.
- **Branding/About:** application/window icon and a Help → About dialog.

### Known limitations & staged work (honest scope)
- **DWG/DXF import fidelity:** unsupported entities are **catalogued and reported**, not
  silently dropped — currently skipped: `HATCH`, `SOLID`, `POINT`, dimensions/leaders inside
  blocks, and proxy/exotic entities. (`SPLINE`/`ELLIPSE` are now imported.)
- **Fonts:** SHX fonts render via a faithful TTF/stroke **substitution**; true SHX
  shape-file parsing is staged. A first-class text-style table is staged.
- **MTEXT:** inline per-character formatting is flattened to plain text on import.
- **Plot:** model space only (no paper-space layouts/viewports); built-in CTB styles only
  (no editable `.ctb` pen tables); no plot stamp / batch publish / raster output.
- **Properties / dialogs:** some deep property groups and per-command modal/dynamic-input
  dialogs are staged; a few numeric-geometry edits are read-only.
- **Scope:** Musa CAD is a **2D** engine; 3D B-rep is not part of this release.

See [`docs/TODO.md`](docs/TODO.md) for the full deferred-work backlog (with rationale).

### DWG support & licensing
DWG import/export is performed by an **external converter** (LibreDWG `dwg2dxf` or the ODA
File Converter) invoked as a **separate process** — no DWG library is linked into or shipped
with Musa CAD, which keeps Musa CAD LGPL-clean. Install a converter separately to enable DWG
(see [`docs/BUILD.md`](docs/BUILD.md)). Dependency licenses and the GPL-boundary evidence are
in [`docs/THIRD_PARTY_LICENSES.md`](docs/THIRD_PARTY_LICENSES.md).

### Build
Build from source per [`docs/BUILD.md`](docs/BUILD.md) (CMake + a C++23 compiler + Qt 6;
optional external DWG converter for DWG support).
