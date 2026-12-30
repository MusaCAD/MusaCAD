# Privacy

Musa CAD doesn't track you. It has no telemetry, no analytics, no account and no ads, and your
drawings never leave your computer. This page is about the program. The full policy, with the
website and donations, is at [musacad.org/privacy](https://musacad.org/privacy/).

## When Musa CAD uses the internet

- **The update check.** At most once a day, Musa CAD asks GitHub (api.github.com) for the latest
  release, or Flathub (flathub.org) if you installed the Flatpak. The request carries nothing
  about you or your drawings, only the name and version of the program. It is on in the packages
  and off in builds you compile yourself. Switch it off in **File > Options**, or set the
  environment variable `MUSACAD_NO_UPDATE_CHECK`.
- **Updates.** When you accept an update, Musa CAD downloads it from the project's GitHub
  releases.
- **ODA File Converter.** When you ask for it in DWG Setup, Musa CAD downloads it from the Open
  Design Alliance (opendesign.com). It is their program, under their terms, and it runs on your
  computer.

- **Modules.** When you open the Available tab of the Modules window, Musa CAD reads the list of
  modules from GitHub (raw.githubusercontent.com), and it downloads a module from there when you
  install it. The request carries only the name and version of the program.

Like any request on the internet, these show the server your IP address. GitHub, Flathub and the
Open Design Alliance handle it under their own privacy policies. I don't receive it.

## Programs on your computer

Musa CAD can let programs that you run, on the same computer and as the same user, read and change
the open drawings. It is **off** until you switch it on in **File > Options**, or start Musa CAD
with `MUSACAD_LIVE=1`. It uses a local socket (a named pipe on Windows) that only you can open. It
does not use the network, and other users cannot reach it. While it is on, Musa CAD keeps a small
file beside the socket, in a folder only you can enter, with the process number, the version and the
name of the drawing in front, so that a program can find it. It is removed when Musa CAD closes.

Musa CAD does not send anything out through it. What a program does with what it reads is up to
that program. An AI tool that you connect with `musacad --mcp` can send the drawing's contents to
the company that runs its model. Look at what the tool does with your data before you use it on
a drawing that is private.

## What stays on your computer

- **Settings**: your options, shortcuts and workspaces.
- **Automatic saves**: copies of drawings with unsaved changes, removed when you save or close
  the drawing.
- **Crash reports**: the version, your system and graphics driver, the file name of the drawing,
  where in the program it stopped, and the last lines of the command line. Those lines can hold
  text you typed, points you picked and the names of files and folders. The drawing itself is not
  in the report. Musa CAD never sends it. Read it before you attach it to an issue.

## What people you share files with can see

- While a drawing is open, a small hidden file beside it holds your user name and the name of
  your computer, so that others in a shared folder can see who has it open. It is removed when
  you close the drawing. After a crash it can stay until the drawing is opened again. The Flatpak
  does not write it, unless you gave it access to the folder.
- A drawing holds what you put in it, with its properties, the paths of its references, and your
  login name if you added it as a field.

## Questions

Write to [pranay@weberq.in](mailto:pranay@weberq.in).
