# AutoLISP in Musa CAD

Musa CAD has an AutoLISP interpreter. You type expressions at the command line, load `.lsp`
files, and make your own commands with `(defun c:NAME ...)`. The routines can run commands, ask
you for points, numbers and words, and read and set system variables. They cannot reach the
objects in the drawing yet (see "What does not work yet" below).

The first half of this page is for people who write and run routines. The second half is for
people who work on the code: the interpreter is a library called `musacad_lisp` (`src/lisp`,
headers in `include/musacad/lisp`, namespace `musacad::lisp`) with no Qt and no drawing in it, and
the command line is joined to it by `LispSession` (`src/command/lisp_*.cpp`).

## Using it

**Typing.** At the `Command:` prompt, a line that starts with `(` is evaluated, and the value is
printed as AutoCAD prints it: `(+ 1 2)` gives `3`, `(princ "hi")` gives `hi"hi"`, `(princ)` gives
nothing. `!name` prints the value of a variable. If the parentheses are not closed, the prompt
becomes `1>` (the number of open lists) and the next line goes on with the expression. The same
works in a script (`.scr`): a line that starts with `(` is an expression, and it may be spread over
several lines. A script stops at a LISP error, as it does at a command that turns down what was
typed.

Where a command asks for something, an expression gives the answer: `(getvar "LASTPOINT")` at a
point prompt, `(* w 2)` for a radius. This is not possible while a routine is waiting itself.

**Your own commands.** `(defun c:SQ () ...)` makes `SQ` a command. Type `SQ` (or click it in the
command search) and the function runs. Define it again and the same command runs the new
function. A name that Musa CAD has already (`c:LINE`) is not made a command, and the command line
says so: use another name.

**Loading files.** `APPLOAD` asks for a `.lsp` file (a file window, or the command line in a
script) and loads it. `(load "name")` finds `name.lsp` in the drawing's folder, in the support
folder, in the folder of the running script, and in the folders you loaded a file from with
`APPLOAD`. It does not read anywhere else: a routine from the internet cannot make Musa CAD read
files that you did not put there. Files in UTF-8 or in Latin-1 (the old Windows code page) load.
Compiled files (`.fas`, `.vlx`) cannot be read, and the message says so. A file loaded this way
cannot write or delete files: the file functions (`open`, `vl-file-delete`, ...) are not there
yet.

**Commands.** `command`, `command-s` and `vl-cmdf` type their arguments into a command, as a
script does: a string as it is, `""` as Enter, a number or a point (`'(1 2)`) as the number or the
point. `PAUSE` hands the command to you for one answer (a click or a typed value), and the
routine goes on after it. At `Select objects:` the pause lasts until you press Enter. A bad
answer is asked again and the pause goes on. `(command)` with nothing in it cancels the command
that is open. A command that the routine leaves open (`(command "LINE" '(0 0))`) goes on with what
you type, as in AutoCAD. `command-s` does not take `PAUSE` and cancels a command that is not
finished. `vl-cmdf` gives `T`, or `nil` when the command does not exist. A command name that does
not exist stops the routine with `Unknown command "NAME".  Press F1 for help.`

`CMDECHO` is a system variable. At 1 the commands a routine runs show their prompts and answers
at the command line; at 0 they do not (a message that turns down what was typed is shown all
the same). Routines usually set it to 0 and put it back in their `*error*` function.

**Asking you.** `getpoint`, `getcorner`, `getdist`, `getangle`, `getorient`, `getint`, `getreal`,
`getstring` and `getkword` put their prompt on the command line and wait. Clicks, object snaps,
tracking, `@` relative points and direct distance work as they do at a command's point prompt.
With a base point (`(getpoint '(0 0) "To: ")`) there is a rubber band. `initget` sets the rules
for the next call: bit 1 no empty answer, 2 no zero, 4 no negative, 128 any text is taken; and
keywords (`"Yes No"`; the capitals are the short form, `LEngth` is typed as `LE`; `"Oui Non _
Yes No"` gives the words after the `_`). A keyword in place of the value is returned as a string.
Enter with nothing typed gives `nil` (`""` for `getstring`). `getdist` and `getangle` take a
number or two points. `entsel`, `nentsel`, `grread`, `getfiled` are not there yet. `alert` writes
its text to the command line.

**System variables.** `getvar` and `setvar` read and set the variables that `SETVAR` knows (and
`SETVAR ?` lists), with the same checks: a value the variable does not take is refused. They also
give `CMDECHO`, `LASTPOINT` (the last point you or a routine gave), `LUNITS`, `LUPREC`, `AUNITS`,
`AUPREC`, `ANGBASE`, `ANGDIR`, `USERI1`-`USERI5`, `USERR1`-`USERR5`, `USERS1`-`USERS5` (kept
while Musa CAD runs, not in the drawing), `PROGRAM` (`musacad`), `ACADVER`, `PLATFORM`,
`MILLISECS`, `DATE` and `CDATE`. A variable that Musa CAD does not have is `nil` for `getvar`
and an error for `setvar`. Variables that are read through a command show the value in the
drawing's units (as `SETVAR` does), so a distance has the number of decimals of `LUPREC`.

**Undo.** A typed expression, or a command of your own, is one step for `U`: all that the
routine and the commands it ran made go back together. An error does not take anything back (as
in AutoCAD): the routine stops where it is, and `U` undoes what was done.

**Esc and long loops.** Esc ends the routine with `; error: Function cancelled`, and your
`*error*` function runs first, if there is one. The commands it runs (`(command "_.undo" "_end")`
is the usual one) run to the end at once. A long loop does not freeze the window: it works in
slices of a few milliseconds, and Esc stops it.

**Errors.** An error that nothing handles is written as `; error: MESSAGE`, with AutoLISP's own
messages (`bad argument type: numberp: nil`, `no function definition: FOO`). `*error*` is called
with the message first, so the usual `(defun *error* (msg) ...)` works.

**Scripts and `--script`.** All of this works without a window. When a routine asks for an answer
(`getpoint`, `PAUSE`), a script supplies it with its next line, as it does for a command. The
script stops with an error if it ends while a routine still waits.

### What does not work yet

- Anything that reaches objects in the drawing: `entget`, `entmod`, `entmake`, `entdel`, `entnext`,
  `entlast`, `handent`, `ssget` and the selection set functions, `entsel`, `tblsearch`,
  `tblnext`, `trans`, `osnap`. They give `no function definition: NAME`, with a note that Musa CAD
  does not have it yet. Stable object handles come first.
- Files and the system: `open`, `findfile`, `getfiled`, `vl-file-*`, `getenv`, `startapp`. No
  routine can write a file or start a program.
- System variables that have no command in Musa CAD: `CLAYER`, `DIMZIN`, `UNITMODE`, `DWGNAME`
  and others. `getvar` gives `nil` for them (the interpreter uses AutoLISP's defaults for
  `DIMZIN` and `UNITMODE`).
- One interpreter serves the window: the variables of a routine are shared by all the drawings
  that are open, where AutoCAD has one for each drawing.
- `(command "NAME")` for a command made with `c:NAME` (a routine cannot start inside another one).
- Typing an expression while a routine waits for its answer.
- Dialogs (DCL), COM (`vla-`, `vlax-`), `acad.lsp`, `autoload`, `*.fas` and `*.vlx`.

## For people who work on the code

## Parts

| File | What is in it |
|---|---|
| `value.hpp`, `value.cpp` | `Value` (16 bytes: integer, real, symbol, subr, or a counted string, list cell, user function or handle), `Symbol`, `SymbolTable`, list helpers, `equal`, the memory count |
| `reader.hpp`, `reader.cpp` | text to forms |
| `printer.hpp`, `printer.cpp` | forms to text (`princ` and `prin1` forms, reals) |
| `interpreter.hpp`, `interpreter.cpp` | the evaluator (a machine with its own stack), `Interpreter`, limits, step and resume |
| `host.hpp`, `host.cpp` | `Host`, `HostResult`, and the list of the functions that need the host |
| `test_host.hpp`, `test_host.cpp` | a host that keeps all in memory, for tests |
| `builtins_*.cpp` | the built-in functions: math, lists, strings, symbols and output, geometry, units |
| `numfmt.*` | numbers to text in the C locale (the program's Qt sets the user's locale) |
| `src/command/lisp_session.cpp` | `LispSession`, the host for the window and scripts, and `LispRoutine`, the command the processor holds while a routine runs |
| `src/command/lisp_commands.cpp` | `command`, `command-s`, `vl-cmdf`, PAUSE |
| `src/command/lisp_input.cpp` | `getpoint` and the other `get` functions, `initget` |
| `src/command/lisp_variables.cpp` | `getvar`, `setvar` |
| `src/command/lisp_files.cpp` | `load`: where a routine may read |

## The language

**Reader.** Symbols are written in upper case. `nil` is the empty value, `T` is a symbol that
holds itself. Integers are 32 bits; a longer integer in the text is read as a real (as AutoLISP
does). `5.`, `.5` and `1e3` are reals. `'x` is `(quote x)`. Strings know `\\ \" \e \n \r \t`, `\nnn`
(octal) and `\U+XXXX`; a backslash before any other character is dropped, so `"C:\temp"` has a
tab in it, as in AutoCAD. Comments: `;` to the end of the line, and `;| ... |;`. `(a . b)` is a
dotted pair. The messages for bad text are AutoLISP's: `malformed list on input`,
`malformed string on input`, `extra right paren on input`, `misplaced dot on input`.

**Data.** Integer (32 bits, arithmetic wraps), real, string (UTF-8), symbol, list (including
dotted pairs), subr (built-in), usubr (made by `defun` or `lambda`), ename, pickset and file. The
last three are opaque handles that the host makes with `Value::handle(Kind::Ename, id)`. They print as
`<Entity name: 7f2a>` and `<Selection set: 3>`. There is no way to change a list in place and
no closure, so data cannot point back at itself: strings and lists are counted, there is no
garbage collector, and a list of any length (or nested any deep) is freed in a loop, not by
recursion.

**Special forms.** `quote`, `function`, `setq`, `if`, `cond`, `progn`, `while`, `repeat`,
`foreach`, `and`, `or`, `lambda`, `defun`. `and` and `or` give `T` or `nil`, not the value of
the last form (AutoLISP does the same). `while` gives `nil`. `repeat` and `foreach` give the value of
the last form they ran. `(defun c:NAME ...)` tells the host (`Host::command_defined`).

**Scope.** Dynamic, as in AutoLISP. `(defun f (a b / x y) ...)` binds `a` and `b` to the
arguments and `x` and `y` to `nil` while `f` runs, and every function `f` calls sees them. The
old values come back when `f` ends, also after an error. A variable and a function share one
name space: a function is the value of its name, so `(setq car 5)` replaces `car`. `foreach`
gives its variable the same treatment: it has its old value after the loop. A symbol that was
never set and one set to `nil` are the same thing (`boundp` is `nil` for both).

**Errors.**

- An error stops the program. If `*error*` is a function it is called with the message (as a
  string) while the variables of the failed functions are still bound, so the usual
  `(defun *error* (msg) (setvar "cmdecho" old) ...)` pattern works. Then the program is over.
  Without a handler the text `; error: MESSAGE` is written to the host.
- `vl-catch-all-apply` catches any error and returns an error object (`type` says
  `VL-CATCH-ALL-APPLY-ERROR`); `vl-catch-all-error-p` and `vl-catch-all-error-message` read it.
  Variables are restored to what they were when `vl-catch-all-apply` was called.
- `(exit)` and `(quit)` raise `quit / exit abort`. Esc raises `Function cancelled`.
- The messages: `bad argument type: numberp: nil`, `bad argument type: stringp 5`,
  `bad argument type: listp 5`, `bad argument value: 0`, `no function definition: FOO`,
  `bad function: 5`, `too few arguments`, `too many arguments`, `divide by zero`,
  `stack overflow`, `out of memory`, `LOAD failed: "name"`,
  `AutoCAD variable setting rejected: "NAME" value`.
  An error from a host function that the host does not have is
  `no function definition: ENTGET`, and the interpreter also keeps a second line for people
  (`Interpreter::error_note()`): "Musa CAD does not have this AutoLISP function yet." The message
  that `vl-catch-all-error-message` returns is the first line only, so routines that compare it
  still work.

## What runs

Every function the first step asked for is there. In groups:

- **Arithmetic and math:** `+ - * / rem 1+ 1- abs fix float min max sqrt expt exp log sin cos atan
  gcd ~ logand logior lsh boole`, the variable `pi`.
- **Comparison:** `= /= < > <= >=` (any number of arguments, numbers or strings), `minusp zerop
  numberp`, `eq`, `equal` (with the fuzz argument, also inside lists).
- **Lists:** `car cdr` and all `cXXr` up to four letters, `cons list append reverse length nth last
  member assoc subst`, `listp atom null not`, `vl-remove vl-position vl-list* vl-list-length vl-consp`.
  `apply mapcar eval` and the functions that take a function (`vl-remove-if vl-remove-if-not
  vl-member-if vl-some vl-every`) are run by the evaluator itself, so a `getpoint` inside them
  can wait. `vl-sort`, `vl-sort-i` and `acad_strlsort` are native.
- **Strings:** `strcat strlen substr strcase vl-string-search vl-string-subst vl-string-trim
  vl-string-left-trim vl-string-right-trim vl-string-position vl-string-elt itoa atoi atof chr ascii
  vl-princ-to-string vl-prin1-to-string read wcmatch vl-string->list vl-list->string`.
  `strlen`, `substr` and the searches count characters, not bytes.
- **Units:** `rtos angtos distof angtof`. They read `LUNITS LUPREC AUNITS AUPREC DIMZIN UNITMODE`
  from the host and use AutoLISP's defaults (2, 4, 0, 0, 0, 0) for any it does not have.
- **Symbols and system:** `set boundp type vl-symbol-name vl-symbolp vl-symbol-value atoms-family
  getvar setvar load gc vl-load-com exit quit vl-exit-with-error`.
- **Errors:** `vl-catch-all-apply vl-catch-all-error-p vl-catch-all-error-message`.
- **Output:** `princ prin1 print terpri prompt write-line`, through `Host::write`. `(princ)`
  with nothing to print returns a symbol with no name and writes nothing.
- **Geometry without a drawing:** `polar angle distance inters`.

`load` finds and reads the file through the host (`Host::find_file`, `Host::read_file`) and runs its
forms one after the other. `vl-load-com` does nothing (there is no COM): a routine that begins with it
goes on and fails later, by name, at the first `vla-` or `vlax-` function.

### Reals in text

`princ` and `prin1` write a real with six significant digits and a `.0` when it is whole
(`3.14159`, `2.0`, `1.23457e+06`), as AutoCAD does for `!pi` and for large coordinates. A routine
that wants more digits uses `rtos`.

## Functions the host provides

These are names in the interpreter that the interpreter does not implement. Each calls
`Host::call(name, args)`. The default host answers "unsupported" and the routine gets
`no function definition: NAME` with the note above. The list is `host_functions()` in `host.hpp`.
`LispSession` (the host of the window) implements `command`, `command-s`, `vl-cmdf`, `initget`,
`getpoint`, `getcorner`, `getdist`, `getangle`, `getorient`, `getreal`, `getint`, `getstring`,
`getkword` and `alert`; the rest are still unsupported. The object and selection groups plug in
there: `LispSession::call` is the one place that dispatches by name.

| Group | Functions |
|---|---|
| Commands | `command command-s vl-cmdf` |
| Objects | `entget entmod entmake entmakex entdel entnext entlast entupd handent getpropertyvalue setpropertyvalue` |
| Selection sets | `ssget ssadd ssdel ssname sslength ssmemb ssnamex sssetfirst ssgetfirst` |
| Asking the user | `getpoint getcorner getdist getangle getorient getreal getint getstring getkword initget entsel nentsel nentselp grread getfiled alert` |
| Tables and coordinates | `tblsearch tblnext tblobjname trans osnap` |
| Files | `findfile open close read-line read-char write-char vl-file-delete vl-file-rename vl-file-copy vl-file-size vl-file-directory-p vl-directory-files vl-mkdir` |
| System | `getenv setenv startapp textscr graphscr redraw getcname setfunhelp` |

`princ`, `prin1`, `print` and `write-line` write to the host's output; when they are given a file
as the second argument they pass the whole call to `Host::call` under their own name. `getvar`
and `setvar` are the interpreter's, and call `Host::getvar` and `Host::setvar`.

## The host

```cpp
class Host {
    virtual void write(std::string_view text) = 0;           // princ, prompt, "; error: ..."
    virtual std::optional<Value> getvar(std::string_view name);
    virtual bool setvar(std::string_view name, const Value& value);
    virtual HostResult call(std::string_view name, std::span<const Value> args);
    virtual std::optional<std::string> find_file(std::string_view name);   // for load
    virtual std::optional<std::string> read_file(std::string_view path);
    virtual bool allow_file(std::string_view path, FileMode mode);         // the file policy
    virtual void command_defined(std::string_view name);                   // (defun c:NAME ...)
};
```

`HostResult` is `done(value)`, `error(message)`, `unsupported()` or `wait()`. `wait()` is how a
function that needs the user (`getpoint`, a `command` stopped at `PAUSE`) stops the program
without a thread. `allow_file` is where the rules for what a routine may read, write or delete
will be asked; the window's host answers yes only to reading under the folders that `load` may
use, and nothing calls it for the other modes yet, because the file functions are not implemented.

### How the window's host is built

The processor sees a routine as one ordinary command, `LispRoutine`, so the window, Esc, the
prompt, the undo group and `has_active_command()` work as for any command. A typed line that starts
with `(` or `!` reaches `CommandProcessor::start_expression` through the `ExpressionHandler` seam;
`(defun c:NAME ...)` registers NAME with `register_external_command`, as modules do; APPLOAD is
registered the same way by the session.

- **Time slices.** The routine runs the interpreter for a few milliseconds (`ICommand::busy`,
  `ICommand::pump`), asks the context to wake it (`CommandContext::wake`), and the window's timer
  calls `CommandProcessor::pump`. A script does not type its next entry while `busy()` is true.
- **`command`.** The call stops the interpreter (`HostResult::wait`), and the session feeds the
  arguments one at a time through `CommandProcessor::feed_line`, which is `submit_line` without the
  history. The command is made by name (`CommandContext::make_command`) and held by the session, as
  `MULTIPLE` holds the one it repeats, so clicks, snaps, FROM and the preview work for it. At PAUSE
  the session waits; the user's input reaches the command through the processor and the session
  goes on with the arguments when the command has taken it (a refused answer asks again).
- **The drawing engine.** When a command ends, the session sends the selection clear that a
  script sends and waits for the engine to take in what was sent (`sync_engine`, `engine_current`),
  as `--script` does, so the next command and the next read see the drawing it made. The window
  gives the processor the two functions; tests leave them out and nothing waits.
- **Undo.** `start_expression` and `start_command` give the routine one group;
  `CommandContext::hold_group` makes `new_group()` return that group while the routine runs.
- **CMDECHO.** `CommandContext::set_echo(false)` hides what commands echo and the prompts they set
  while the session feeds them; what turns down an input (`is_rejection`) is still shown.
- **Output.** `princ` and the rest write through `CommandProcessor::print` into
  `CommandOutput::append_text`, so a script does not read "Invalid selection" in a routine's own
  text as a refused input. Lines that start `; error: ` go through `append_line`: a script stops at
  them.
- **Variables.** The variables that SETVAR names are read and set by running their commands with
  their prompt and messages caught (`CommandProcessor::Capture`): the value is the `<default>` of
  the prompt and a setting is refused when the command answers with a refusal. The few variables
  that have no command, or whose command opens a window, are written out in `lisp_variables.cpp`.
- **Files.** `find_file` and `read_file` read only under the drawing's folder, the support
  paths, folders loaded from with APPLOAD, and the script's folder. `.fas` and `.vlx` are refused.

## Running a program, stopping and going on

```cpp
musacad::lisp::TestHost host;                 // or the drawing's host
musacad::lisp::Interpreter lisp(host);
auto st = lisp.eval_text("(setq p (getpoint \"From: \")) (distance p '(0 0))");
// st == Status::Waiting: lisp.pending()->name == "getpoint", ->args[0] is "From: "
st = lisp.resume(point);                      // the user's answer; runs on
// st == Status::Done: lisp.result()
```

The evaluator keeps its frames in a vector on the heap, not on the C++ stack. Every step
either evaluates the form in `cur` or gives the value in `val` to the frame on top. Because the
whole state is plain data the machine can stop between two steps and go on later:

- `Status::Waiting`: a host function returned `wait()`. `pending()` says which and with what.
  `resume(value)` goes on with that value as its result; `resume_error(text)` makes it fail with
  `text`; `resume_cancel()` fails with `Function cancelled` (Esc).
- `Status::Running`: `run(max_steps)` used up its steps. Call `run` again. This is the time slice
  for the UI thread, so a long loop does not freeze the window.
- `begin_text` and `begin` set a run up without starting it. `reset` drops a run (and gives
  the variables of its functions back).

A program can wait inside `mapcar`, `apply`, `foreach`, `while`, `cond`, `vl-remove-if`, `eval`,
user functions, and `vl-catch-all-apply`. A few built-ins call back into the program on the native stack,
at present only `vl-sort` and `vl-sort-i` (the predicate); they cannot wait, and a `getint` in there
is the error `input is not allowed here`. `Limits::max_nested` bounds how deep this can go.

**Limits** (`Limits`): `max_frames` (default 100,000; past it `stack overflow`, with no use of the
native stack), `max_steps` (0 means none), `max_memory` (bytes of lists and strings, default 1 GB; past it
`out of memory`), `max_nested`. **Cancel:** `request_cancel()` may be called from another thread;
the program stops with `Function cancelled` at its next check (every 256 steps), and `*error*`
runs. Everything else belongs to one thread.

The memory count is per thread and runs while an interpreter runs: two interpreters on one thread
share it.

## Where the reference is silent

The tests say "reference" next to the values that Autodesk's AutoLISP Reference gives. Where the
reference does not say, the interpreter does this:

- `(+)`, `(*)`, `(-)` and `(/)` with no argument give `0`. With one argument `(- x)` is the
  negative, and `(/ x)` and `(* x)` are `x`.
- `sqrt` of a negative number and `log` of zero or less give `bad argument type: numberp: X`.
- `substr` with a start below 1 or a negative length: `bad argument value: N`.
- `fix` of a real outside the 32-bit integers gives a real. `lsh` with a negative count shifts
  right with the sign carried. `expt` gives an integer when both arguments are integers, the
  power is not negative and the result fits.
- `eq` on two reals with the same value is `T` (AutoLISP says `nil` for two separate reals).
- `subst` goes into sublists. `vl-sort` drops an item that is neither less nor greater than its
  neighbour when the predicate is `<` or `>` (use `<=` or `>=` to keep them). This is the
  behaviour that AutoLISP programmers describe for `vl-sort`; the reference does not mention it.
- In `angtos`, degrees/minutes/seconds precision 0 shows degrees, 1 minutes, 2 whole seconds, 3 and
  more decimals of a second, with the minutes and seconds not padded (`45d0'0"`). Surveyor's units
  write `N 45d E` (`N45dE` with `UNITMODE` 1) and `E`, `N`, `W`, `S` for the four directions.
- `rtos` modes 3 and 4 count a drawing unit as one inch. A tie in rounding goes away from zero
  (`(rtos 0.125 2 2)` is `"0.13"`).
- The wording of `bad argument type` follows the messages that AutoCAD users report: a colon after
  `numberp` and `fixnump` (`numberp: nil`), none after the others (`stringp nil`, `listp 5`).

These were not checked against a running AutoCAD: the exact wording of the errors in the list
above, `stack overflow` as the message for runaway recursion, the one-argument cases of the
arithmetic functions, and the dropped items of `vl-sort`. Each is in one place (`builtins_common.cpp`, `builtins_math.cpp`) and easy to
change.

## Tests and benchmark

One Catch2 file for each area: `test_lisp_reader`, `test_lisp_eval`, `test_lisp_math`,
`test_lisp_lists`, `test_lisp_strings`, `test_lisp_units`, `test_lisp_geometry`,
`test_lisp_errors`, `test_lisp_resume` (stepping, waiting, limits, cancel). The expected values are the
examples of the AutoLISP Reference where it gives them, and values worked out by hand from its
text for the rest. No routine is taken from another collection.

`test_lisp_host` tests the window's host with a command processor that has no window and no
engine: typed expressions, `command` and PAUSE, the `get` functions and `initget`, variables,
`c:` commands, `load` and APPLOAD, Esc, the time slices, the undo group, and scripts. The
command-line end-to-end check (`tests/cli_check.cmake`) runs a script with routines through the real
executable. `MUSACAD_SELFTEST=lisp musacad_app` runs routines in the real window with the real
engine (`src/ui/lisp_tests.cpp`).

`musacad_bench_lisp` (built with the developer tools, `tests/bench_lisp.cpp`) times a loop of a
million additions, a recursive function, and a long list, and prints the seconds.

## Not there yet

- The drawing functions above, and the host that implements them (stable object handles and the
  in-place edit come first). They plug into `LispSession::call`.
- Files (`open`, `read-line`, ...) and the trust prompts; `*.fas` and `*.vlx` are not read.
- One interpreter for each open drawing (the window has one).
- Evaluating an expression typed in the middle of a command.
- `defun-q`, `vl-registry-*`, `vla-*`/`vlax-*`, `vlax-curve-*`, DCL, `autoload`, `acad.lsp`.
- The check that a routine's functions all exist (`--lisp-check`).
