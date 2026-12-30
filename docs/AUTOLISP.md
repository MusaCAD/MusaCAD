# AutoLISP interpreter (developer notes)

Musa CAD has an AutoLISP interpreter in the tree: a library called `musacad_lisp`
(`src/lisp`, headers in `include/musacad/lisp`, namespace `musacad::lisp`). This page says what
the library does today. It is for people who work on the code. A page for users will come when
routines can reach the drawing.

The library is the language only. It has no Qt in it and no drawing, and nothing in the program
calls it yet: it is not connected to the command line or to the script runner. A routine can
compute, print, and ask a *host* for the rest. The host is an abstract class
(`include/musacad/lisp/host.hpp`). The tests use `TestHost`.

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
without a thread. `allow_file` is where the rules for what a routine may read, write or delete will be asked;
nothing calls it yet, because the file functions are not implemented.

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

`musacad_bench_lisp` (built with the developer tools, `tests/bench_lisp.cpp`) times a loop of a
million additions, a recursive function, and a long list, and prints the seconds.

## Not there yet

- The drawing functions above, and the host that implements them (stable object handles and the
  in-place edit come first).
- Files (`open`, `read-line`, ...) and the trust rules; `*.fas` and `*.vlx` are not read.
- `defun-q`, `vl-registry-*`, `vla-*`/`vlax-*`, `vlax-curve-*`, DCL, `autoload`, `acad.lsp`.
- The check that a routine's functions all exist (`--lisp-check`).
