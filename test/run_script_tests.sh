#!/bin/sh
# Integration tests for the scripting system (headless .dbg scripts).
# ctest runs this as script_tests.
#
#   ./test/run_script_tests.sh [path/to/maxivmac]
#
# Environment:
#   MAXIVMAC_TEST_ROM   Mac Plus ROM   (default: data/roms/MacPlus.ROM)
#   MAXIVMAC_TEST_ROM_SE  Mac SE ROM  (default: data/roms/MacSE.ROM; the SE test
#                       is skipped without it)
#   MAXIVMAC_TEST_ROM_II  Mac II ROM  (default: data/roms/MacII.ROM)
#   MAXIVMAC_TEST_DISK  bootable System 6 HFS image
#                       (default: extras/disks/608.hfs, the verify.sh disk)
#   MAXIVMAC_OUT_DIR    scratch dir for screenshots (default: a temp dir)
#
# Tests that need the disk are SKIPped when it is absent; the disk is
# copied before use because the emulator writes to it.  Exit status is 1 if
# any test FAILs, 77 (skipped, to ctest) without the Mac Plus ROM, 0 otherwise.
set -u

DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "$DIR" || exit 1
EMU="${1:-$DIR/bld/macos/maxivmac}"
ROM="${MAXIVMAC_TEST_ROM:-$DIR/data/roms/MacPlus.ROM}"
ROM_SE="${MAXIVMAC_TEST_ROM_SE:-$DIR/data/roms/MacSE.ROM}"
RUN_MODEL=MacPlus  # model and ROM of run()/run_many(); the SE test switches them
RUN_ROM="$ROM"
DISK="${MAXIVMAC_TEST_DISK:-$DIR/extras/disks/608.hfs}"
SCRIPTS="$DIR/test/scripts"

[ -x "$EMU" ] || { echo "ERROR: emulator not found at $EMU"; exit 1; }
[ -f "$ROM" ] || { echo "SKIP all: ROM not found at $ROM"; exit 77; }

WORK="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-script-tests.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
MAXIVMAC_OUT_DIR="${MAXIVMAC_OUT_DIR:-$WORK/out}"
export MAXIVMAC_OUT_DIR
mkdir -p "$MAXIVMAC_OUT_DIR"

PASS=0
FAIL=0
SKIP=0
SKIPPED=""

pass() { echo "PASS  $1"; PASS=$((PASS + 1)); }
fail() { echo "FAIL  $1: $2"; FAIL=$((FAIL + 1)); }
skip() { echo "SKIP  $1: $2"; SKIP=$((SKIP + 1))
    SKIPPED="$SKIPPED
  $1 ($2)"; }

# run <script> [with-disk]  -> sets $RC and $OUT (combined output)
run() {
    script="$1"
    args=""
    if [ "${2:-}" = disk ]; then
        cp "$DISK" "$WORK/disk.hfs"
        args="$WORK/disk.hfs"
    fi
    # Deliberately run from an unrelated directory: data/ lookup must not
    # depend on the current directory.
    case "$script" in /*) ;; *) script="$SCRIPTS/$script" ;; esac
    OUT="$(cd "$WORK" && "$EMU" --headless --silent --model=$RUN_MODEL --rom="$RUN_ROM" \
        --dbg-script="$script" $args </dev/null 2>&1)"
    RC=$?
}

# run_many <script>...  -> several --dbg-script flags, in order, on the disk
run_many() {
    cp "$DISK" "$WORK/disk.hfs"
    flags=""
    for sc in "$@"; do flags="$flags --dbg-script=$sc"; done
    OUT="$(cd "$WORK" && "$EMU" --headless --silent --model=$RUN_MODEL --rom="$RUN_ROM" \
        $flags "$WORK/disk.hfs" 2>&1)"
    RC=$?
}

# expect <name> <script> <rc> [grep-pattern] [disk]
expect() {
    name="$1"; script="$2"; want="$3"; pat="${4:-}"; disk="${5:-}"
    if [ -n "$disk" ] && [ ! -f "$DISK" ]; then
        skip "$name" "disk $DISK not found (set MAXIVMAC_TEST_DISK)"
        return
    fi
    run "$script" $disk
    if [ "$RC" -ne "$want" ]; then
        fail "$name" "exit $RC, wanted $want"
        echo "$OUT" | tail -5
    elif [ -n "$pat" ] && ! echo "$OUT" | grep -q "$pat"; then
        fail "$name" "output lacks '$pat'"
        echo "$OUT" | tail -5
    else
        pass "$name"
    fi
}

# ── Needs only a ROM ───────────────────────────────────
expect "default-timeout 100ms is 0.100 s"  units_timeout.dbg     4 "expired after 0.100 s emulated"
expect "wait ... 50ms is 0.050 s"          explicit_timeout.dbg  4 "expired after 0.050 s emulated"
expect "unknown command exits 2"           bad_command.dbg       2 "FAIL"
expect "bad timeout exits 2"               bad_wait_arg.dbg      2 "cannot parse timeout"
expect "overflowing timeout exits 2"      huge_timeout.dbg      2 "cannot parse timeout"
expect "mouse commands parse and run"      mouse_cmds.dbg        0 "script completed"

expect "exit <code> sets the exit status"          exit_code.dbg         3 "Exiting with code 3"
expect "exit 0 ends the run early"                 exit_zero.dbg         0 "Exiting with code 0"
expect "screenshot prints the absolute path"       shot_path.dbg         0 "Screenshot saved: /.*shot_path_test.png"

run /nonexistent/script.dbg
if [ "$RC" -eq 2 ]; then pass "missing script exits 2"; else fail "missing script exits 2" "exit $RC"; fi

# The X flag after ASR/ASL, read after an instruction that leaves it alone.
run xflag_lazy.dbg
if [ "$RC" -eq 0 ] && echo "$OUT" | grep -A1 "X after ASR" | grep -q '0000 0001 0000 0001'; then
    pass "X flag survives a later instruction that does not set it (ASR, ASL)"
else
    fail "X flag survives a later instruction that does not set it (ASR, ASL)" "exit $RC: $(echo "$OUT" | grep -A1 'X after ASR' | tr '\n' ' ')"
fi

# Headless needs a model; without one it used to crash on a null machine.
OUT="$("$EMU" --headless --silent --rom="$ROM" 2>&1)"; RC=$?
if [ "$RC" -eq 2 ] && echo "$OUT" | grep -q -- "--model"; then pass "headless without --model exits 2 with a message"; else fail "headless without --model exits 2 with a message" "exit $RC"; fi

# A line that does not get what it asked for ends the run, naming the file,
# line and command.  $1 = wanted status, the rest is the line.
refused() {
    want="$1"; shift
    printf '# line 1\n%s\nexit 0\n' "$*" > "$WORK/refused.dbg"
    expect "refused with $want: $*" "$WORK/refused.dbg" "$want" "at $WORK/refused.dbg:2: "
}

refused 2 'set showtext maybe'
refused 2 'set no-such-setting 1'
refused 2 'set default-timeout soon'
refused 2 'show no-such-setting'
refused 2 'launch'
refused 2 'break'
refused 2 'break NoSuchSymbol'
refused 2 'tbreak NoSuchSymbol'
refused 2 'watch NoSuchSymbol'
refused 2 'until NoSuchSymbol'
refused 2 'break screen "no-such.png"'
refused 2 'source no-such-file.dbg'
refused 2 'source'
refused 2 'print nosuchthing'
refused 2 'trace traps NoSuchTrap'
refused 2 'info nosuchthing'
refused 2 'exit soon'
refused 2 'wait ?'
refused 2 'frobnicate now'
refused 2 'type "snow ☃"'
refused 1 'delete 99'
refused 2 'drive mount /no/such/directory'
refused 1 'drive mount "/no/such/directory"'
refused 1 'log file "/no/such/directory/x.log"'
# Under a plain file: missing directories are made, and root may make any.
: > "$WORK/plain-file"
refused 1 "screenshot \"$WORK/plain-file/x.png\""

printf 'shutdown\nexittoshell\n' > "$WORK/guestcmd.dbg"
expect "a second guest command before the first is taken fails" "$WORK/guestcmd.dbg" 1 "guest has not yet taken"
printf 'shutdown\n' > "$WORK/guestcmd.dbg"
expect "a guest command nobody took fails"  "$WORK/guestcmd.dbg" 1 "script did not finish"

# Typed at the prompt, the same mistake only prints: the session goes on.
printf 'exit 7\n' > "$WORK/typed.in"
printf 'set showtext maybe\nbreak NoSuchSymbol\n' | cat - "$WORK/typed.in" > "$WORK/typed2.in"
OUT="$(cd "$WORK" && "$EMU" --headless --silent --debugger --model=MacPlus --rom="$ROM" < "$WORK/typed2.in" 2>&1)"; RC=$?
if [ "$RC" -eq 7 ] && echo "$OUT" | grep -q "Cannot resolve"; then pass "the prompt forgives what a script may not"; else fail "the prompt forgives what a script may not" "exit $RC"; fi

# `source`: a file that sources itself ends at a limit, naming file and line.
printf '# line 1\nsource "%s"\n' "$WORK/self.dbg" > "$WORK/self.dbg"
expect "a file that sources itself is refused" "$WORK/self.dbg" 2 "self.dbg:2: files nested more than 16 deep"
printf 'source "%s"\n' "$WORK" > "$WORK/srcdir.dbg"
expect "sourcing a directory is refused" "$WORK/srcdir.dbg" 2 "cannot open"
# A line longer than any buffer stays one line (split, it would exit 2).
{ printf 'fail "'; head -c 5000 /dev/zero | tr '\0' x; printf '"\n'; } > "$WORK/long.dbg"
expect "a very long script line is one line" "$WORK/long.dbg" 1 "FAIL: xxxx"

# `step` and its like in a script: the lines after them run.
printf 'wait for 1s\nstepi\nstepi 2\nnext\nnext 3\nexit 7\n' > "$WORK/step.dbg"
expect "a script goes on after step, stepi and next" "$WORK/step.dbg" 7 "Exiting with code 7"
printf 'wait for 1s\nstepi\n' > "$WORK/step_last.dbg"
expect "a step on the last line ends the script" "$WORK/step_last.dbg" 0 "script completed"

# The memory commands as the debugger's guide writes them.
printf 'find $400000 $420000 4E56\nfind $400000 $420000 4E 56 0000\nprint (pc + 2).w\nset *CurApRefNum.w = $0005\nset *$900.w = 5\nprint CurApRefNum\nexit 0\n' > "$WORK/mem.dbg"
expect "find takes hex bytes, and .w works on a name and on ( )" "$WORK/mem.dbg" 0 "64 matches"
printf 'find 0 100 4E5\n' > "$WORK/mem.dbg"
expect "find refuses an odd number of hex digits" "$WORK/mem.dbg" 2 "Cannot parse pattern element '4E5'"

# With --debugserver there is no one connected while the script runs.
printf 'exit 0 1\n' > "$WORK/served.dbg"
OUT="$(cd "$WORK" && "$EMU" --headless --silent --model=MacPlus --rom="$ROM" \
    --debugserver="$WORK/dbg.sock" --dbg-script="$WORK/served.dbg" 2>&1)"; RC=$?
if [ "$RC" -eq 2 ] && echo "$OUT" | grep -q "unexpected '1'"; then
    pass "a script's error under --debugserver is printed"
else
    fail "a script's error under --debugserver is printed" "exit $RC"
fi

# ── Needs a bootable disk ──────────────────────────────
expect "boot to Finder"                    boot_wait.dbg         0 "text match" disk
expect "a timed out wait exits 4"          must_timeout.dbg      4 "TIMEOUT" disk

# A Mac II can switch itself off (a Plus or SE only says it is safe to)
ROM_II="${MAXIVMAC_TEST_ROM_II:-$DIR/data/roms/MacII.ROM}"
if [ -f "$ROM_II" ]; then
    RUN_MODEL=MacII RUN_ROM="$ROM_II"
    # Without the forgetting of mounts in SonyDevice::reset() this ends at the "?".
    # At 1x: at the default speed the ROM does not come back from this jump.
    name="a reset with the disk still in boots from it again"
    if [ -f "$DISK" ]; then
        cp "$DISK" "$WORK/reset.hfs"
        OUT="$(cd "$WORK" && "$EMU" --headless --silent --speed=0 --model=MacII --rom="$ROM_II" \
            --dbg-script="$SCRIPTS/reset_inserted_disk.dbg" "$WORK/reset.hfs" 2>&1)"; RC=$?
        if [ "$RC" -eq 0 ]; then pass "$name"; else fail "$name" "exit $RC"; echo "$OUT" | tail -5; fi
    else
        skip "$name" "disk $DISK not found (set MAXIVMAC_TEST_DISK)"
    fi
    expect "a Mac that switches off before the script ends fails" shutdown_unfinished.dbg 1 "did not finish" disk
    RUN_MODEL=MacPlus RUN_ROM="$ROM"
else
    skip "a Mac that switches off before the script ends fails" "Mac II ROM not found"
fi

expect "open File menu" menu_open.dbg 0 "script completed" disk
if [ -f "$MAXIVMAC_OUT_DIR/menu_open.png" ] && [ -f "$MAXIVMAC_OUT_DIR/menu_desktop.png" ]; then
    if cmp -s "$MAXIVMAC_OUT_DIR/menu_open.png" "$MAXIVMAC_OUT_DIR/menu_desktop.png"; then
        fail "menu screenshot differs from desktop" "images identical (menu did not open)"
    else
        pass "menu screenshot differs from desktop"
    fi
    # Determinism: an identical second run must give identical pixels.
    cp "$MAXIVMAC_OUT_DIR/menu_open.png" "$WORK/first_menu.png"
    run menu_open.dbg disk
    if cmp -s "$WORK/first_menu.png" "$MAXIVMAC_OUT_DIR/menu_open.png"; then
        pass "identical runs give identical screenshots"
    else
        fail "identical runs give identical screenshots" "screenshots differ"
    fi
fi

expect "key and type edit a new folder name" type_verify.dbg 0 "script completed" disk
expect "pick Apple menu item" menu_pick.dbg 0 "script completed" disk
expect "Restart boots from the same disk again" restart_keeps_disk.dbg 0 "script completed" disk
# The same from the SE, whose RESET does not go through the host's eject and
# re-insert (the Mac II test below covers that path with a disk still in).
if [ -f "$ROM_SE" ]; then
    RUN_MODEL=MacSE; RUN_ROM="$ROM_SE"
    expect "Mac SE: Restart boots from the same disk again" restart_keeps_disk.dbg 0 "script completed" disk
    # The SE ROM reads one word at an odd address while it starts.
    if [ -f "$DISK" ]; then
        for flag in "" --report-odd-access; do
            name="odd accesses are reported only when asked for (${flag:-no option})"
            cp "$DISK" "$WORK/odd.hfs"
            n="$(cd "$WORK" && "$EMU" --headless --silent --model=MacSE --rom="$ROM_SE" $flag \
                --dbg-script="$SCRIPTS/boot_wait.dbg" "$WORK/odd.hfs" 2>&1 | grep -c '^odd access: ')"
            if [ -n "$flag" ] && [ "$n" -gt 0 ]; then pass "$name"
            elif [ -z "$flag" ] && [ "$n" -eq 0 ]; then pass "$name"
            else fail "$name" "$n reports"; fi
        done
    else
        skip "odd accesses are reported only when asked for" "disk $DISK not found"
    fi
    RUN_MODEL=MacPlus; RUN_ROM="$ROM"
else
    skip "Mac SE: Restart boots from the same disk again" "SE ROM $ROM_SE not found (set MAXIVMAC_TEST_ROM_SE)"
fi

# --disk-snapshot: the guest may write, the image on the host must not change.
if [ -f "$DISK" ]; then
    cp "$DISK" "$WORK/snap.hfs"
    BEFORE="$(cksum < "$WORK/snap.hfs")"
    (cd "$WORK" && "$EMU" --headless --silent --model=MacPlus --rom="$ROM" --disk-snapshot \
        --dbg-script="$SCRIPTS/restart_keeps_disk.dbg" "$WORK/snap.hfs" >"$WORK/snap.out" 2>&1)
    SRC=$?
    if [ "$SRC" -eq 0 ] && grep -q "script completed" "$WORK/snap.out" \
        && [ "$BEFORE" = "$(cksum < "$WORK/snap.hfs")" ]; then
        pass "--disk-snapshot leaves the image unchanged"
    else
        fail "--disk-snapshot leaves the image unchanged" "exit $SRC or image modified"
    fi
else
    skip "--disk-snapshot leaves the image unchanged" "disk $DISK not found"
fi
expect "wait text recent sees text drawn before it" text_recent.dbg 0 "Text already drawn" disk
expect "plain wait text does not see older text"    text_not_recent.dbg 4 "TIMEOUT" disk
expect "clear text empties the recent buffer"       text_cleared.dbg    4 "TIMEOUT" disk
expect "recent honours its window"                  text_too_old.dbg    4 "TIMEOUT" disk

expect "expect and log succeed"                     expect_ok.dbg       0 "] Finder is up" disk
expect "failed expect reports the line and exit 1"  expect_fail.dbg     1 "expect_fail.dbg:5: expect text" disk
expect "failed expect lists the recent text"        expect_fail.dbg     1 "recent text (newest last" disk
expect "failed wait reports its line too"           must_timeout.dbg    4 "must_timeout.dbg:3: wait text" disk
expect "fail reports its line and the recent text"  fail_context.dbg    1 "fail_context.dbg:3: fail" disk

expect "if text takes the then branch"             if_text.dbg         0 "menu bar was drawn" disk
expect "if text takes the else branch and can wait" if_text.dbg        0 "after the conditional wait" disk
expect "on text handlers fire (once and repeating)" on_handler.dbg      0 "handler saw the File menu" disk
expect "on text once fires"                         on_handler.dbg      0 "handler saw the welcome banner" disk
expect "a failing handler names its on line"        on_fail.dbg         1 "on_fail.dbg:3" disk
expect "a handler that would wait is rejected"      on_bad_wait.dbg     2 "cannot run from a handler"

# Key timing: a polling program (the KeyMap low-memory global) must see the key.
keymap_after() { echo "$OUT" | grep -A1 "$1" | tail -1; }
if [ -f "$DISK" ]; then
    run key_hold.dbg disk
    held="$(keymap_after 'KeyMap while a is held')"; released="$(keymap_after 'KeyMap after release')"
    case "$held" in *'174: 0100 '*) ok=1 ;; *) ok=0 ;; esac
    case "$released" in *'174: 0000 0000 0000 0000'*) ok=$ok ;; *) ok=0 ;; esac
    if [ "$RC" -eq 0 ] && [ "$ok" -eq 1 ]; then pass "key hold: KeyMap shows the key while held"; else fail "key hold: KeyMap shows the key while held" "held: $held; released: $released"; fi
    run key_plain_poll.dbg disk
    during="$(keymap_after 'KeyMap during a plain key press')"
    after="$(keymap_after 'KeyMap afterwards')"
    case "$during/$after" in *'174: 0100 '*/*'174: 0000 0000'*) pass "plain key lasts long enough to be polled" ;; *) fail "plain key lasts long enough to be polled" "during: $during; after: $after" ;; esac
else
    skip "key hold: KeyMap shows the key while held" "disk $DISK not found"
    skip "plain key lasts long enough to be polled" "disk $DISK not found"
fi

# `source` inside a script: a wait in the sourced file must not drop the lines
# after it, nor the lines after the `source` itself.
if [ -f "$DISK" ]; then
    rm -f "$MAXIVMAC_OUT_DIR"/src_*.png
    cat > "$WORK/source_outer.dbg" <<EOF
set default-timeout 120s
source "$SCRIPTS/source_inner.dbg"
screenshot "src_outer_after"
EOF
    run "$WORK/source_outer.dbg" disk
    if [ "$RC" -eq 0 ] && [ -f "$MAXIVMAC_OUT_DIR/src_inner_after_wait.png" ] \
        && [ -f "$MAXIVMAC_OUT_DIR/src_inner_end.png" ] && [ -f "$MAXIVMAC_OUT_DIR/src_outer_after.png" ]; then
        pass "source keeps the lines after a wait"
    else
        fail "source keeps the lines after a wait" "exit $RC; $(ls "$MAXIVMAC_OUT_DIR" | tr '\n' ' ')"
    fi

    rm -f "$MAXIVMAC_OUT_DIR"/multi_*.png
    run_many "$SCRIPTS/multi_a.dbg" "$SCRIPTS/multi_b.dbg"
    if [ "$RC" -eq 0 ] && [ -f "$MAXIVMAC_OUT_DIR/multi_a.png" ] && [ -f "$MAXIVMAC_OUT_DIR/multi_b.png" ]; then
        pass "several --dbg-script files run in order"
    else
        fail "several --dbg-script files run in order" "exit $RC"
    fi
else
    skip "source keeps the lines after a wait" "disk $DISK not found"
    skip "several --dbg-script files run in order" "disk $DISK not found"
fi

# ── Start-up: what was asked for is there, or the script never runs ──
echo "exit 0" > "$WORK/noop.dbg"

# boot <name> <rc> <grep-pattern> [options]...  -> a headless run of noop.dbg
boot() {
    name="$1"; want="$2"; pat="$3"; shift 3
    # an option may be given only once, so a test's own --model or --rom replaces ours
    case " $* " in *" --model="*) ;; *) set -- --model="$RUN_MODEL" "$@" ;; esac
    case " $* " in *" --rom="*) ;; *) set -- --rom="$RUN_ROM" "$@" ;; esac
    OUT="$(cd "$WORK" && "$EMU" --headless --silent --dbg-script="$WORK/noop.dbg" "$@" 2>&1)"
    RC=$?
    if [ "$RC" -ne "$want" ]; then
        fail "$name" "exit $RC, wanted $want"
        echo "$OUT" | tail -5
    elif ! echo "$OUT" | grep -q -e "$pat"; then
        fail "$name" "output lacks '$pat'"
        echo "$OUT" | tail -5
    else
        pass "$name"
    fi
}

boot "a good start runs the script"        0 "Exiting with code 0"
boot "missing --rom names the path"        3 "cannot load ROM '/nonexistent/x.rom'" --rom=/nonexistent/x.rom
echo short > "$WORK/short.rom"
boot "truncated ROM is refused"            3 "cannot load ROM" --rom="$WORK/short.rom"
boot "missing disk names the path"         3 "disk image '/nonexistent/d.hfs'" /nonexistent/d.hfs
boot "missing shared folder"               3 "/nonexistent/dir" --shared=/nonexistent/dir
boot "unknown model"                       2 "unknown model 'MacPluss'" --model=MacPluss
boot "misspelt hub key names it"           2 "option 'kye'" --scsi3=daynaport --eth=hub:127.0.0.1:5555,kye=x
boot "unknown --eth kind"                  2 "kind 'slrip'" --scsi3=daynaport --eth=slrip
boot "bad --eth-mac"                       2 "bad --eth-mac" --scsi3=daynaport --eth-mac=nonsense
boot "bad --eth-latency"                   2 "bad --eth-latency" --scsi3=daynaport --eth-latency=fast
boot "unknown SCSI device"                 2 "--scsi3: unknown SCSI target" --scsi3=daynaprot
boot "bad --net-redir"                     2 "bad --net-redir" --net-redir=tcp:nonsense
boot "unknown serial mode"                 2 "unknown serial mode" --serial-a=lopback
boot "--eth and --scsiN take a separate value" 0 "DaynaPORT" --scsi3 daynaport --eth none --eth-latency 1ms
boot "separate --net-redir value"         2 "bad --net-redir" --net-redir tcp:nonsense
boot "--eth with no value"                2 "needs a value" --eth
boot "bare --eth=hub joins 127.0.0.1:5555" 0 "backend hub" --scsi3=daynaport --eth=hub
boot "missing hub key file"                3 "start-up failed" --scsi3=daynaport \
    --eth=hub:127.0.0.1:5555,key=/nonexistent/key

# ── Every option, given no value, an empty one, a wrong one or two ──
LIMIT=""
command -v timeout >/dev/null && LIMIT="timeout 60"
# usage <options>...  -> status 2 and an "Error:" line, before anything is booted
usage() {
    # a mistake that is let through would run for ever, so there is a limit
    OUT="$(cd "$WORK" && $LIMIT "$EMU" --headless --silent "$@" </dev/null 2>&1)"; RC=$?
    if [ "$RC" -eq 2 ] && echo "$OUT" | grep -q "Error"; then
        pass "usage error: $*"
    else
        fail "usage error: $*" "exit $RC: $(echo "$OUT" | tail -2)"
    fi
}

# name | a good value | a wrong value ("-": any text is accepted here)
while IFS='|' read -r opt good bad; do
    usage "$opt"
    usage "$opt="
    [ "$bad" = - ] || usage --model=MacSE "$opt=$bad"
    case "$opt" in
        --dbg-script | --shared | --net-redir | --slip-redir) ;; # may be repeated
        *) usage "$opt=$good" "$opt=$good" ;;
    esac
done <<'OPTIONS'
--model|MacSE|MacPluss
--ram|4M|banana
--speed|1|fast
--screen|512x342|wide
--scale|2|0
--log-start|1|x
--log-count|1|x
--snapshot-interval|1|x
--max-instructions|1|x
--rom|x.rom|-
--romdir|x|-
--title|x|-
--diag|scsi|-
--serial-a|pty|lopback
--serial-b|pty|lopback
--trace|x|-
--trace-cpu|x|-
--record|x|-
--verify|x|-
--dbg-script|x.dbg|-
--shared|.|-
--eth|none|slrip
--eth-mac|02:00:00:aa:bb:cc|nonsense
--eth-latency|1ms|fast
--net-redir|tcp:8080:10.0.2.15:80|tcp:nonsense
--slip-redir|tcp:8080:10.0.2.15:80|tcp:nonsense
--scsi0|none|disk
--scsi6|none|daynaport,bogus
OPTIONS

usage --debugserver=
usage --headless=1
usage --silent=yes
usage --report-odd-access=1
usage --no-such-option
usage ""
usage a.mac b.mac
usage --debugger --debugserver
usage --model=MacSE --eth=slirp
usage --model=MacSE --eth-mac=02:00:00:aa:bb:cc
usage --model=MacSE --eth-latency=1ms
usage --model=MacII --report-odd-access
usage --model=MacSE --record=a --verify=b
usage --model=MacSE --verify=b --speed=1
usage --model=MacSE --log-start=1
usage --model=MacSE --snapshot-interval=1
usage --model=MacSE --max-instructions=1

# ── Every script command, given a wrong, empty or surplus argument ──
while IFS= read -r line; do
    refused 2 "$line"
done <<'COMMANDS'
run now
continue now
step zero
step 0
step 1 2
stepi x
next x
finish now
until
until 1000 2000
break
break 1000 whenever
tbreak
delete 1 2
disable x
enable x
watch
rwatch
awatch
commands x
ignore 1
x
print
print 1 2
set
set default-timeout 1s 2s
set showtext on off
show default-timeout extra
find
disas 1000 +x
trace maybe
diag no-such-subsystem
info nothing
info break extra
log nonsense
backtrace now
help run extra
source
source a b
quit now
exit 256
exit -1
exit x
exit 0 1
drive sideways
drive mount ""
showtext on off
screenshot
screenshot ""
screenshot "a.png" extra
wait
wait 5x
wait 1s extra
wait text ""
wait text "a" 5x
wait text "a" 1s extra
expect text
expect screen
if
if text "a"
on
on text "" log "x"
clear now
timeout
timeout 1s 2s
fail "a" "b"
type
type ""
type "a" "b"
key
key nosuchkey
key nosuch+a
clearkeys now
launch ""
launch "a" 1s extra
exittoshell now
shutdown now
click
click 1
click 1 2 3
drag 1 2
move 1
move 1 2 3
move 99999 1
mousedown 1
mouseup 1 2
dialog extra
debugger now
COMMANDS

echo ""
echo "PASS: $PASS  FAIL: $FAIL  SKIP: $SKIP"
[ -z "$SKIPPED" ] || echo "Not run:$SKIPPED"
[ "$FAIL" -eq 0 ]
