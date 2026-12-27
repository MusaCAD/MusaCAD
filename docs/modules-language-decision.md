<!-- SPDX-License-Identifier: LGPL-3.0-or-later -->
<!-- Copyright (C) 2026 Pranay Kiran -->

# How modules are written, and why (MD-152)

Decided 27 December 2026, after reviewing the alternatives against the code as it actually
stands. This records the reasoning so it does not have to be rediscovered, and so anyone
proposing a change knows what the change has to beat.

## The decision

**Lua 5.4.9, embedded, for modules. One stable C ABI for everything outside the process.
Python stays out of process. The Module API is what I promise, not the Lua version.**

## Why the question is usually asked wrongly

Lua, Rust and C++ are not competing for the same job.

| Tier | What it is | How it is served |
|---|---|---|
| Modules | User-written extensions, loaded at run time, no compiler | **Embedded Lua** |
| Automation | Another program drives Musa CAD | **The C ABI** (Python, Rust, C++, Go, C#) |
| Native plugins | Musa CAD calls *into* the extension during editing | **Not built. Deferred.** |

The first two are solved. Only the third is open, and it is open deliberately.

## What was considered

- **Embedded Python** — rejected. CPython cannot be restricted enough for downloaded code
  without a large, permanent security burden, and it drags in interpreter versions, wheels,
  native extensions and Windows runtime packaging. The out-of-process binding already covers
  everything Python is genuinely better at: NumPy, databases, batch work, ERP.
- **JavaScript (QuickJS or Qt)** — rejected. Once packages, the filesystem and the network
  are forbidden, the ecosystem advantage disappears and only a larger runtime remains.
  Worth revisiting only if modules ever need real web-style interfaces.
- **WebAssembly** — deferred. The right answer for untrusted, compute-heavy, independently
  distributed plugins. Wrong for a drafter writing thirty lines, who would first have to
  install a toolchain.
- **Luau** — rejected for now, on its own criterion: it earns its keep when a public
  marketplace accepts code from unknown authors. Modules here are source-only (`main.lua`
  required), curated and inspectable. Revisit **together with** a marketplace, not before.

## Why Lua survived

Small enough to read: 864 KB of source, 26 files, compiled in, no second package ecosystem
to manage — which is what makes it comfortable inside Flatpak. Fast to start, deterministic,
and easy to sandbox precisely because its standard library is small.

## The sandbox, and what it is not

Module code gets base, table, string, math and utf8. Nothing else.

- `os`, `io`, `package`, `debug` are never opened
- `load`, `loadfile` and `dofile` are set to nil
- `require` is replaced by a host function that loads only the module's own scripts,
  so a module can be split across files without reaching anything outside itself
- `string.dump` is removed, closing the other route to producing bytecode
- Chunks load in **text mode only** — hostile bytecode is the usual way out of a Lua sandbox
- An instruction-count hook plus a wall-clock deadline stops runaway scripts
- A custom allocator caps memory

**What this does not protect against, and must be said plainly:** Flatpak isolates Musa CAD
from the host. It does nothing to isolate a module from a drawing. Anything Musa CAD can
reach, a module reaching through Musa CAD can influence. The sandbox is the only thing
standing between a bad module and the drawing when it is installed from a file, because nothing
verifies who made that file.

Two things narrow this. A module declares in its manifest what it touches (`draw`, `read`,
`erase`), and a call it did not declare is stopped. And the modules MusaCAD publishes come from a
signed list with the SHA-256 of each.

## Third-party listings: out of scope

The list holds only modules MusaCAD publishes. That is deliberate. Listing somebody else's module
vouches for it, and today there is nothing behind such a promise. Before accepting any, all three
are needed: **signing** with a key per author that can be revoked, **review** of the source of every
version by written rules, and **capabilities enforced rather than merely declared** for everything a
listed module can ask for. [MODULES.md](MODULES.md#the-modules-musacad-publishes) says the same to
the people who write modules.

## Future-proofing

These are the decisions that exist purely so today's choices can be undone later.

1. **Version the Module API, not the runtime.** Modules target **Module API 1.x**. Lua is an
   implementation detail. This is what makes every other item on this list possible.
2. **Keep `CommandRegistry` language-neutral.** It is the seam where a module becomes a
   command. Lua is its first consumer; AutoLISP will be the second; a native ABI could be the
   third. No Lua type may leak into it.
3. **Module data lives in the drawing, not in the module.** Balloons, parts lists and symbols
   are ordinary blocks and block attributes, so a drawing opens correctly in AutoCAD and in a
   Musa CAD without the module installed. A module must never be required to read a drawing
   it wrote.
4. **Transactions around module runs**, so a script that fails or is stopped leaves no
   half-edited drawing.
5. **Lua 5.5 is scheduled, not urgent.** 5.4 is end of life, but the serious historical
   escapes need either bytecode loading or the debug library, and both are closed here.
   **Trigger to move: any 5.4 vulnerability that does not require the debug library.**
   Item 1 is what keeps this a maintenance task rather than a breaking change.

## Native plugins: the condition for building them

The C ABI is **outbound only** — callers drive Musa CAD, it never calls back. So a custom
object snap, a new entity type, grip behaviour, a render overlay or a drag-time callback
cannot be written in any language today. The gap is real and named, not hypothetical.

Build a native SDK only when a real extension shows that it cannot be done in Lua, cannot be
done through external automation, cannot be solved by adding a generally useful operation to
the core, and is worth the cross-platform support it will cost. When that day comes: **one
versioned C ABI with a host struct carrying `abi_version` and `struct_size`** — never
separate Rust and C++ architectures, and nothing of Qt, the STL or C++ exceptions across the
boundary. A native plugin is a trust decision, not a safe one; Rust changes nothing about that.

## AutoLISP

Every serious AutoCAD alternative supports it, because decades of routines are the switching
cost. It matters most to civil, survey and drafting-services firms, and least to the
mechanical work in front of me now.

So it is a roadmap item, not the next one: mechanical drafting features are what I can put in
front of real drafters this month. AutoLISP is what opens a market I cannot otherwise reach.
When it comes, it attaches at the same seam as Lua — item 2 above is what makes that cheap.
