# Scripting

New debugger commands that let you drive the guest Mac — type text,
press keys, wait for things to appear on screen, take screenshots,
launch apps, and shut down.  These compose freely with existing
debugger commands (breakpoints, tracing, memory inspection), so you
can instrument a scripted run.

Commands that inject guest-side actions (`launch`, `exittoshell`,
`shutdown`) require the maxivmac INIT (which provides SharedDrive) in the
guest's System Folder.  It is part of this repository: the "maxivmac Tools"
floppy image `data/system/tools.hfs` holds a built copy (source in
`macsrc/init`).  Attach it as a second disk, drag **maxivmac INIT** into the
System Folder and restart:

```sh
maxivmac --model=MacPlus boot.hfs data/system/tools.hfs
```

## Script time and guest time

**Read this before choosing any duration.**  `s` and `ms` in a script are
*script time*: time of the emulated CPU.  The guest's own clock (`TickCount`,
the menu bar clock, its 60 Hz tick) runs slower than that by the `--speed`
factor, which is **16x by default**:

| | default (16x) | `--speed=0` (1x) |
|---|---|---|
| `wait for 16s` lets the guest see | 1 s | 16 s |
| one guest tick lasts | about 266 ms of script time | about 16.6 ms |

The screen, timeouts and input all move once per guest tick, so at the default
speed nothing shorter than about 266 ms changes what you see.  Where you mean
the guest's clock, give the time in **guest ticks** with the suffix `t`
(`wait for 2t`; 60 ticks are one guest second), which is right at every speed.

## A complete run

What you need:

1. A ROM you own, named `<MODEL>.ROM` (`MacSE.ROM`), in the current
   directory or `data/roms/`, or named with `--rom=PATH`.
2. A System disk you own, with the program to test on it and, for `launch`,
   **maxivmac INIT** in its System Folder (above).  Once, in a window.
3. A script, here `smoke.dbg`:

```
# smoke.dbg - boot, start the program, check what it says, keep a picture
set default-timeout 120s
wait text "Special"                      # the Finder has drawn its menu bar
launch "Test Disk:My App"                # fails the run if it does not start
expect text "My App is ready" 30s recent 60s # status 1 if it never says so
wait for 2t                              # let the screen catch up
screenshot "result"
exit 0
```

```sh
MAXIVMAC_OUT_DIR=out maxivmac --model=MacSE --headless --disk-snapshot \
    --shared=shared --dbg-script=smoke.dbg test.hfs
echo "status $?"        # 0 passed; see the table below for the rest
```

`--disk-snapshot` leaves `test.hfs` as it was, `--shared=shared` (optional)
shows that host folder on the desktop as a volume named after it, and the picture is
`out/result.png`.  Replace the disk name, the program's path and its text with
your own.

## Address errors (--report-odd-access)

A 68000 (Plus, SE, Classic) stops with system error 2 on a word or long access
at an odd address.  The emulator carries on, so such a bug passes every test
here and fails on the real Mac.  With `--report-odd-access` each place in the
guest that does it is printed once, on stderr:

```
odd access: word read at $00000E19, pc near $004347F6, a0=... instruction 5987169
odd access: long write at $001FF001, pc near $0001A2B4, a0=... instruction 90211; running application "My App"; CODE 2 +$01A4; procedure DrawScore
```

- `at` is the odd address, `pc near` the instruction (the program counter may
  already point a few bytes past it).
- `CODE 2 +$01A4` is segment 2 of the running application, 0x1A4 bytes in, as
  its linker map counts them.  `procedure` is shown when the program was built
  with MacsBug symbols; otherwise look the offset up in the link map.
- A line without those names is from the ROM or the system.  The Mac SE ROM
  makes one such access at start-up.
- A report does **not** change the exit status.  To fail a test on it, keep
  stderr and search it: `grep -q 'odd access.*running application "My App"'`.
- Only 68000 models check; `--report-odd-access` with a 68020 model is refused
  (exit status 2).

## Core model

Scripting is built on two existing debugger concepts:

1. **Breakpoints** — extended with new condition types (text match,
   screen match, power-off).
2. **Script suspension** — when a script hits `wait` or `continue`,
   execution suspends; the remaining lines resume automatically when
   the debugger next stops.

`wait` is sugar for: create a temporary breakpoint + continue.  When
the breakpoint fires, the temp BP is deleted and the script resumes
at the next line.  This means `wait` composes with all existing
breakpoint features (conditions, ignore counts, attached commands).

## Invocation

Scripts are regular `.dbg` files, run with existing flags:

```sh
maxivmac --model=MacPlus --headless --dbg-script=build.dbg boot.hfs    # headless, max speed
maxivmac --model=MacPlus --debugger --dbg-script=build.dbg boot.hfs    # visible window, drops to prompt on finish
```

`boot.hfs` is your own System disk; the disk is written to unless you add
`--disk-snapshot`.  `--headless` needs `--model` (or a `.mac` file).  The ROM
is `<MODEL>.ROM` in the current directory or `data/roms/`, or `--rom=PATH`
([BUILDING.md](../BUILDING.md) lists every place searched).

`--headless` runs without a window at maximum speed (a cold System 6 boot
to the Finder takes ~2.5 s of wall time).  Without `--debugger`, the
script is run in *unattended script mode*, where the exit status tells
you what happened:

| Status | Meaning |
|---|---|
| 0 | the script ran to the end (`[script completed]`) or ran `exit 0` |
| 1 | the script failed: an `expect` was not met, `fail` ran, `exit 1`, something a command asked for did not happen (a screenshot not saved, a folder not mounted, a `launch` whose program did not start), or the emulated Mac stopped before the script ended |
| 2 | it is written wrongly: a bad option, an unreadable script file, an unknown or ambiguous command, an argument that cannot be understood (a bad setting or timeout, an unresolvable symbol, key or trap), words left over after a command, a `commands` block |
| 3 | something asked for at start is not there (ROM, disk image, network) |
| 4 | a `wait` ran out of time |
| 5 | an option ended the run before the script did: `--trace`, `--trace-cpu`, `--record` or `--verify` at the instruction budget (`--max-instructions`, 30,000,000 unless given) or the golden file's end, or `--log-count` |

Any non-zero status is a failure; `exit N` sets the status you give it, 0 to
255.

Each command takes exactly the arguments shown on this page: anything missing,
empty or left over is an error.  Quote text and paths that hold spaces or `/`
(an unquoted `/` is read as an operator).  A comment starts with `#`, on a line
of its own or after a command and a space.  `step`, `stepi`, `next`, `finish`
and `until` work in a script: the next line runs when they are done.

A command that does not get what it asked for ends the run at once, and
the report names the script file, line and command:

```
Cannot resolve 'NoSuchSymbol'
FAIL: bad script command
  at /work/build.dbg:12: break NoSuchSymbol
```

Typed at the `(dbg)` prompt, the same command only prints its message and
the session goes on.

For timeouts, failed `expect`s and `fail`, the output ends with the failing
command and what the guest was doing, and a screenshot is saved (see
[screenshot](#screenshot)):

```
EXPECT FAILED: text "Cannot open MacTCP" not seen within 5.000 s emulated (2506752000 units)
  at /work/ping.dbg:42: expect text "Cannot open MacTCP" 5s
  recent text (newest last, 10 of 87):
    [   21.329s] DrawString "File"
    ...
    [   21.553s] DrawString "Trash"
```

(the script file and line, the command as written, and the last ten strings
the guest drew with the emulated time of each).

The run is deterministic: with the same ROM, disk image, and script, two
runs produce byte-identical screenshots and CPU traces (verified by
`test/run_script_tests.sh`).  Input timing is in emulated time, so
wall-clock speed does not matter.  A fixed `wait for` is still a guess
about how busy the guest is (the Finder is sometimes slow for a few
seconds after boot); synchronise on something the guest draws instead,
e.g. `mousedown 52 9` then `wait text "Eject"`.

Since it's just a `.dbg` file, you can also `source build.dbg` from
the interactive debugger prompt.

`--dbg-script` may be given several times; the files run one after another
as a single script, in the order given (a `wait` in the first holds the
second back).  A file that cannot be read stops the run with status 2 before
anything executes.

### source

```
source "other.dbg"
```

Runs the file's lines in place: they execute next, before the lines that
follow the `source` line, and a `wait` inside the file suspends the whole
script as usual.  The path is relative to the emulator's **current working
directory** (not the script's), and must be quoted when it contains `/`
(the tokenizer reads an unquoted `/` as an operator).  Files may be nested 16
deep (more is taken to be a file that sources itself: status 2).

## New breakpoint types

The existing `break` command gains new condition types.  All
breakpoint features work with these: `commands`, `ignore`, `disable`,
`enable`, `delete`, conditional expressions.

### break text

```
break text "pattern"
```

Fire when the guest *draws* text containing the substring.  This is an
**event** match, not a screen reader: the emulator watches the A-line
traps that render text and compares the strings they are given.  It
sees:

| Trap | Text source |
|---|---|
| `DrawString` | Pascal string (menu titles and items, window titles, Finder icon names, most UI labels) |
| `DrawText`, `StdText`, `TextBox` | text buffer (`start`/`count` honoured), e.g. dialog static text, TextEdit, alert bodies |
| `ParamText` | the four substitution strings of an alert/dialog (when they are set) |

Strings are converted from MacRoman to UTF-8; the pattern is a plain
case-sensitive substring.  Run with `showtext on` to see exactly what is
captured and discover patterns.

Consequences worth knowing:

- A plain `wait text` only matches text drawn **after** it is armed.  The
  Finder menu bar is drawn once at boot; `wait text "File"` issued after the
  desktop is up will not see it, but `wait text "Special"` issued before
  boot completes will.  To also match text drawn shortly *before* the
  command ran, add `recent` (see [Recent text](#recent-text)); to check
  for something already on screen use `wait screen`, or pull the menu down
  again (`mousedown`) so it is redrawn.
- The match fires while the guest is still drawing.  The framebuffer shown
  by `screenshot` is updated at the end of each guest tick, so add
  `wait for 2t` (two ticks) before a screenshot that should contain the text.
- Text rendered by other means (bitmap fonts blitted by an application,
  QuickDraw `CopyBits` of pre-rendered text, PICTs) is invisible to it.
- Needs `data/debug/traps.def` (found automatically, see BUILDING.md).
  With the definitions missing the emulator prints a warning at start-up.

Adding another trap is a one-line `traps.def` edit: give a Pascal-string
parameter the type `Text`, or a buffer/start/count triple the types
`TextBuf`/`TextStart`/`TextCount`.

### break screen

```
break screen "reference.png"
break screen "reference.png" <percent>
```

Fire when the framebuffer matches a reference PNG.  Checked once per
guest tick.

Match is by percentage of identical pixels.  Default threshold is
99.85% — just enough to ignore a 16×16 cursor anywhere on a 512×342
screen.  Override with a second argument: `break screen "desktop.png"
95` requires 95% of pixels to match.

The reference PNG must be at the same bit depth as the emulated
screen — comparison is raw pixel values, not color-matched.

Future: use the PNG alpha channel as a mask — only non-transparent
pixels are compared.  This lets you match a region of the screen
(e.g. a dialog box) regardless of what's behind it.

### break off

```
break off
```

Fire when the machine powers off (Mac II and later).  On machines
without power-off hardware, this breakpoint will never fire.

## Time units

Every duration in a script (`wait` timeouts, `wait for`,
`set default-timeout`) is measured in **scheduler units** of emulated time,
not wall-clock time.  One unit is 1/64 of a 68000 clock cycle
(`kCycleScale` = 64), which is about 1/1000 of an instruction.  A Mac
Plus/SE/Classic (7.8336 MHz) runs 501,350,400 units per emulated second;
a Mac II (clockMult 2) runs twice that.  These are CPU cycles: at `--speed=N`
(default 4, that is 16x) the guest's own clock sees only 1/2^N of them, so one
of its 60 Hz ticks lasts 2^N x 16.6 ms of script time.  A cold boot of System 6.0.8 to the
Finder on a Plus takes about 11.4e9 units (23 s emulated, ~2.5 s of wall
time when headless).

A bare number is a raw unit count.  Suffixes (written directly after the
number, `20s` or `20 s`) make durations readable:

| Suffix | Meaning |
|---|---|
| `s` | emulated seconds (converted with the running machine's clock) |
| `ms` | emulated milliseconds |
| `M`, `k` | x 1,000,000 / x 1,000 **raw units** (not cycles) |
| `c` | raw units (explicit) |
| `t` | guest ticks (60 per guest second, whatever the speed) |
| `off`, `none` | no timeout (only valid where a timeout is expected; `wait for`, `hold` and `recent` need a time above 0) |

Prefer `s`/`ms`; the `M`/`k` forms are small amounts of emulated time
(1M = 2 ms on a Plus).

The default timeout is 60 s of **guest** time (3600 ticks), whatever
`--speed`: about 60 s of script time at `--speed=0`, 958 s at the default speed
(`set default-timeout`).  Timeouts
are checked once per guest tick: about 266 ms of script time at the default
speed, about 17 ms at `--speed=0`.  A suffix not in the table is an error.

## The `wait` command

```
wait <condition> [timeout]
```

Create a temporary breakpoint with the given condition, then continue
execution.  When the breakpoint fires, it's deleted and the script
resumes at the next line.  If the timeout expires first, the command
fails.

`wait` accepts the same conditions as `break`, plus any existing
breakpoint target:

| Form | What it waits for |
|---|---|
| `wait text "pattern"` | Text match |
| `wait text "pattern" 20s` | Text match with explicit timeout |
| `wait text "pattern" recent` | Text drawn in the last 5 s (emulated), or from now on |
| `wait text "pattern" 20s recent 2s` | ... with a timeout and a 2 s look-back window |
| `wait screen "ref.png"` | Screen match |
| `wait screen "ref.png" 20s 95` | Screen match with timeout + threshold (percent) |
| `wait for 2s` | Run for a fixed amount of emulated time (never fails) |
| `wait off` | Power-off |
| `wait $40122E` | PC hits address |
| `wait main` | PC hits symbol |
| `wait trap GetResource` | Trap fires |

**Timeout:** Each `wait` carries a deadline (in emulated time, see
[Time units](#time-units)).  Whichever fires first (condition or timeout)
wins.  The timeout defaults to the value set by `set default-timeout`; `wait ... off` waits forever.

**On timeout failure:**
- Print `TIMEOUT: wait (bp N) expired after ...` to the debugger output,
  followed by what it was waiting for, the script `file:line: command`, and
  the recent text (see [expect](#expect))
- Save `timeout-screenshot.png` in `$MAXIVMAC_OUT_DIR`, or in the current
  working directory when that is not set
- In unattended script mode (`--dbg-script` without `--debugger`): exit
  with status 4
- With `--debugger` the run ends with status 4 too; to look around before a
  script gives up, put a `break` or `debugger` line in it

**Interactive use:** If you type `wait` at the prompt with no pending
script, it behaves like `tbreak <condition>` + `continue` — stops
when the condition fires and shows the prompt.

### Recent text

The emulator keeps the last 256 strings the guest drew, each with the
emulated time it was drawn.  `wait text "x" recent [<window>]` checks that
history first: if a string containing `x` was drawn within the last
`<window>` (default 5 s of emulated time) the command is satisfied at once
and the script carries on (it prints `Text already drawn 0.214 s ago ...`);
otherwise it waits as usual.  Without `recent` nothing changes: only text
drawn after the command counts, so a script cannot be satisfied by a stale
string from an earlier step.

```
wait text "Special"
wait for 200ms
wait text "File" 1s recent     # the menu bar was drawn before the wait
clear text                     # forget everything drawn so far
wait text "File" 1s recent     # ... so this now times out
```

`clear text` empties the buffer: use it right before the action whose
reaction you want to match, so `recent` only sees text drawn from then on.
`info text [n]` lists the last `n` (default 20) strings with their emulated
times.  The buffer is the same one the failure messages print.

## Other new commands

### expect

```
expect text "pattern" [timeout] [recent [window]]
expect screen "ref.png" [timeout] [pct]
```

Exactly like `wait text` / `wait screen` (same arguments, same defaults, same
`recent` option), but the intent is an assertion: when the condition is not
met in time the script fails with `EXPECT FAILED: ...`, the `file:line:
command` of the `expect`, the last ten strings the guest drew, a
`timeout-screenshot.png`, and exit status 1.  Use `wait` to synchronise and
`expect` to check an outcome; the only difference is how the failure reads.

### log

```
log "Finder is up"
```

Print the message, prefixed with the emulated time, to the debugger output
(stdout), so a test log reads as a story: `[   21.543s] Finder is up`.
Quote the message: `log` with an unquoted first argument is the older
command that shows the guest's debug log (`log 20`, `log grep x`,
`log file path`).

### if

```
if text "pattern" [recent [window]] then <command> [else <command>]
```

Branch on what the guest drew lately (the [recent-text](#recent-text)
buffer; the look-back window defaults to 5 s of emulated time).  The `then`
command runs when a string containing the pattern was drawn in the window,
otherwise the `else` command (if there is one).  The command is any single
script command, including `wait`: the rest of the script carries on after it.
Both commands are looked up when the line is read, so a misspelt one in the
branch not taken stops the script too.  `then` and `else` are keywords only when unquoted, and there is one level: an
`else` always belongs to the nearest `if` on the line.

```
# MacTCP may or may not complain; either way carry on
click 345 306 hold 300ms
wait for 2s
if text "Cannot open MacTCP driver" then click button "OK"
```

### on

```
on text "pattern" [once] do <command>
on list
on clear
```

A reactive handler: whenever the guest draws text containing the pattern,
run `<command>`, no matter which line the script is on or what it is waiting
for.  This is the scripted form of "dismiss that alert if it ever shows up".
`once` removes the handler after it first fires; without it a dialog that is
redrawn runs the command again, so prefer `once` for key presses.

The command runs while the guest is in the middle of drawing, so it must not
resume the CPU or wait: `key`, `type`, `click` (including `click button`, which
reads the dialog being drawn), `drag`, `move`, `mousedown`, `mouseup`,
`clearkeys`, `screenshot`, `log`, `fail`, `exit`, `launch`, `exittoshell`,
`shutdown`, `clear`, `showtext` are accepted; anything else is rejected when
the handler is set up (exit status 2).  A `fail` in a handler reports
`at on text "..." (script:line)`.

```
on text "Replace existing" once do key return
on text "Application has unexpectedly quit" do fail "guest crashed"
```

`on list` shows the handlers, `on clear` removes them all.

> `commands ... end` blocks still read the console, not the script (exit
> status 2 in unattended mode).  `on` and `if` are the script-file
> replacements for the breakpoint-reactive uses (`ontext`).

### set default-timeout

```
set default-timeout <duration>
```

Set the default timeout for `wait` commands that don't specify their own.
Takes `5s`, `500ms`, `1M`, `off` or a raw unit count (see
[Time units](#time-units)).  Default: 60 s of guest time.  Old scripts may
say `timeout <duration>`, which means the same.

### type

Inside quotes, `\"` is a quote and `\\` a backslash; any other backslash is
an ordinary one.

```
type "hello world"
```

Inject text as keystrokes.  Only the characters of the keys of a US
keyboard can be typed (printable ASCII, with and without shift): an
accented letter such as `é`, a tab or any other character is refused
(`no key types one of the characters in …`, status 2 in a script) and
nothing of the text is typed.  Each character produces a key-down/key-up
pair.  Does not resume the guest — just enqueues input.

### key

```
key return
key cmd-K
key cmd-shift-S
key a hold 1s                    # keep it down for a second
key shift hold 3s                # a modifier on its own (e.g. shift at boot)
```

Inject a single key press, optionally with modifiers.  Does not resume
the guest — just enqueues a key-down/key-up pair into the input queue.
`hold <duration>` (same units as everywhere, see [Time units](#time-units))
sets how long the key stays down; without it the key is down for two of the
guest's 60 Hz ticks.  A key held longer than the guest's repeat threshold (about a quarter
of a second) auto-repeats in a text field, as on a real keyboard.

**Modifiers:** `cmd`, `shift`, `opt`, `ctrl` — combined with `-`.

**Special keys:** `return`, `enter`, `tab`, `escape`, `delete`, `space`,
`left`, `right`, `up`, `down`, `f1`–`f12`.

#### Key timing

Events are queued in scheduler units (see [Time units](#time-units)).
`key` presses modifiers 10,000 units before the key, holds the key for
`hold` (default two of the guest's ticks: 267M units on a Plus at the default
16x speed, 16.7M at `--speed=0`) and releases the modifiers 10,000 units after the key; the next key follows
160,000 units after the previous event.  `type` still uses short presses:
each character is down for 80,000 units (~0.16 ms emulated) and the next
follows 160,000 units after the previous one's press.  Guest software sees
every transition as its own keyboard event, which is what typing needs
(verified with `type` into a Finder rename field), but a program that
*polls* the keyboard state (`GetKeys`, the `KeyMap` low-memory global at
`$174`) instead of using events can miss a short press.  A plain `key` is
long enough for a program that polls at least once a tick; for one that polls
less often (a slow game loop) use `key ... hold`.  Two presses of the same key
in a row may look like one to such a program: put a `wait for` between them.
If
the queue is empty the first event is immediate; subsequent events are
scheduled after the last queued key event.

To see what the guest sees, read the key map while the key is held:
`key a hold 1s`, `wait for 500ms`, `x/8bx 0x174` (key code 0 is bit 0 of the
first byte; the tests do exactly this).

`type` and `key` both push to the same queue — you can interleave
them freely, and the timing is cumulative.

### Mouse: click, drag, move, mousedown, mouseup

```
click 120 80                    # quick click
click 52 9 hold 1s              # press, hold 1 s, release
click button "OK"               # centre of a dialog button
drag 22 9 30 40                 # press at (22,9), glide to (30,40), release
drag 22 9 30 40 hold 1s         # ... dwell 1 s on the target before releasing
move 200 100                    # just move the pointer
mousedown 52 9                  # press (optionally after moving)
mouseup
```

Coordinates are Mac screen pixels (0,0 = top-left of the 512x342 Plus
screen).  Like `type` and `key`, mouse commands only **queue** events; the
guest runs when the script next waits, so follow them with `wait for` or
`wait text`.  Gestures queue behind each other (a `mouseup` after a
`drag` is delivered after the drag completes).

**Timing.**  The emulated mouse takes one event per **guest** tick, and after
a button event ignores input for 4 guest ticks.  The gestures space their
events in **script** time (the table below), which passes faster than the
guest's ticks above `--speed=0`: events queued closer together than a guest
tick are delivered on successive guest ticks, so a `hold` shorter than a few
guest ticks (about 1 s of script time at 16x) is stretched.
`click x1 y1 x2 y2` is an older spelling of `drag`.

| Gesture | Timeline (script time) |
|---|---|
| `click x y` | legacy: move, press, release; the device stretches the press to about 4 guest ticks. Fine for buttons, too quick for pull-down menus |
| `click x y hold D` | move, press 33 ms later, release after `D` (at least 83 ms) |
| `drag x1 y1 x2 y2` | move, press, wait 100 ms, 10 glide steps 0.1 s apart, dwell 0.3 s (`hold D` overrides; min 133 ms), release |
| `mousedown [x y]`, `mouseup`, `move x y` | one event each, queued after earlier gestures |

To open a menu and look at it: `mousedown 52 9`, `wait for 1s`,
`screenshot "menu"`, `mouseup`.  To choose an item, use `drag` from the
menu title to the item.

### info keys

```
info keys
```

Show the pending input queue — future key-down/key-up events and
the time (in units) each is due.  Useful for debugging when keystrokes
aren't being consumed as expected.

### clearkeys

```
clearkeys
```

Discard all pending key events from the input queue.

### showtext

```
showtext on
showtext off
showtext
```

Toggle live display of captured text to the console.  When enabled,
every `Text`-typed trap parameter is printed as it fires:

```
[text] DrawString: "Open"
[text] ParamText: "Save changes to \"MyFile\"?"
```

Useful for discovering what strings to match with `wait text` or
`break text`.  With no argument, toggles.

### launch

```
launch "Shared Drive:My App"
launch "Test Disk:My App" 60s    # how long it may take to appear
```

Launch an application by its Mac path and wait until it is running.  The INIT
handles this via the host→guest command channel — the emulator tells the INIT
to call `_Launch` with the given path.

The command succeeds when the guest's running application carries the file's
name and has stayed so for half a guest second.  If that has not happened in
time (default 20 guest seconds: no INIT, a wrong path, a damaged program or a
file that is not one) the run fails with `LAUNCH FAILED` and status 1.  Half a
guest second is 8 s of script time at the default speed, so what the program drew
first is by then older than `recent`'s 5 s: check for it with a window
(`expect text "Ready" 30s recent 60s`).  In an
`on` handler it is checked while the script's own wait goes on, and a script
that ends before the program appeared fails.

The INIT's jGNE filter runs in the context of the current app, so
`_Launch` is valid — it terminates the current app and starts the
new one.  Under MultiFinder, `_Launch` should spawn a new process
instead of replacing the current one, but this needs testing.

### screenshot

```
screenshot "label"
```

Save the current framebuffer as `label.png` (the `.png` is added if the
name has no extension) and print the file it wrote, as an absolute path,
on stdout: `Screenshot saved: /out/label.png`.  A relative name is written under
`$MAXIVMAC_OUT_DIR` when that environment variable is set (the directory
is created), otherwise relative to the **current working directory** of
the emulator process, not the script's directory.  An unwritable path
exits with status 1 in unattended mode.

On `fail` and on a `wait` timeout, `fail-screenshot.png` /
`timeout-screenshot.png` are saved the same way.

The framebuffer is updated once per guest tick, so a screenshot taken
in the same instant a `wait text` fires may not show that text yet; put
`wait for 2t` first (see [Script time and guest time](#script-time-and-guest-time)).

### exittoshell

```
exittoshell
```

Queue an `_ExitToShell` command to the INIT, terminating the current
application.  Under non-MultiFinder this returns to the Finder (or
whatever launched the app).

### shutdown

```
shutdown
```

Queue a `_ShutDown` command to the INIT — the Mac goes through its
normal shutdown sequence.  This is guest-side shutdown, not emulator
termination.

The script must wait for shutdown to complete:
- Mac Plus/SE: displays "You may now switch off your Macintosh
  safely" — use `wait text` to detect it.
- Mac II: powers off — use `wait off`.

### exit

```
exit [code]
```

End the run with the given exit status (default 0) and print `Exiting with
code N`.  Lines after it do not run.  Use `exit 0` to stop a script early
and `exit N` to report your own status; `fail` is `exit 1` with a message,
a screenshot and the failure context.

### fail

```
fail "something went wrong"
```

Terminate the emulator with exit code 1 and print the message, the script
`file:line: command` and the recent text (as for `expect`) to the debugger
output.  Useful in `commands` blocks on breakpoints to catch error
conditions early.

## Script suspension and resumption

When a script (`source` or `--dbg-script`) encounters a command that
resumes the CPU (`wait`, `continue`, `run`), execution **suspends**:
the remaining lines are saved.  When the debugger next stops (any
breakpoint, timeout, or manual interrupt), the script **resumes**
from the next line.

This means scripts are linear sequences of commands interspersed with
wait points.  No nesting, no recursion, no re-entrancy.

**What happens at a user breakpoint during a `wait`:**

If you have `break GetResource` active and a `wait text "Open"` is
running, the address breakpoint fires first.  The script is still
suspended.  You get the interactive prompt.  When you type `continue`,
the CPU resumes and the `wait text` timeout keeps ticking.  When the
text breakpoint eventually fires (or times out), the script resumes.

This means user breakpoints compose: they interrupt execution, you
inspect, you continue, and the script picks up where it left off.

## Composability with existing commands

`break text` and `break screen` are regular breakpoints, so the other
debugger features (`ignore`, `disable`, `delete`, tracing, memory inspection)
work with them.  In a script file use [`on`](#on) and [`if`](#if) to react to
what the guest draws; a `commands ... end` block reads its list from the
interactive console, so in unattended script mode it is rejected with exit
status 2.

```
# Handlers, active whatever the script is waiting for
on text "Replace existing" once do key return
on text "Error" do fail "compile error"

# Trace every instruction between two UI events
wait text "Open"
trace insn on
key return
wait text "MyFile.c"
trace insn off

# Stop at a trap during a compile
break GetResource
key cmd-K
wait text "Build succeeded" 50s
```

At the `(dbg)` prompt a persistent breakpoint can carry its own commands:

```
(dbg) break text "Replace existing"
(dbg) commands 1
> key return
> continue
> end
```

## Example: build an INIT with THINK C

This needs a System disk that starts up in THINK C (your own copy; THINK C is
not included) and a `shared` folder holding the project.  Run it with

```sh
maxivmac --model=MacPlus --headless --dbg-script=build.dbg --shared=shared thinkc-build.hfs
```

```
# build.dbg - build the INIT with THINK C.  Every wait has a time limit, so a
# run that goes wrong ends with exit status 4 instead of sitting there.
set default-timeout 60s

# Dismiss an unexpected "Replace?" dialog
on text "Replace existing" once do key return

# THINK C launches, shows Open dialog
wait text "Open"
key tab
type "Shared Drive"
key return

# Project opens, source window visible
wait text "SharedDrive.c"

# Build
key cmd-K
wait text "Save code resource" 120s
key return

# Back to editor = build complete
wait text "SharedDrive.c"
shutdown
wait text "switch off" 60s
```
