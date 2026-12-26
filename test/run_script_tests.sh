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
# Single quotes mean it here: the $ of $400100 is the debugger's hex and the
# backticks are those of the Markdown that is read.
# shellcheck disable=SC2016
set -u

DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "$DIR" || exit 1
EMU="${1:-$DIR/bld/macos/maxivmac}"
# run() starts it from another directory
case "$EMU" in /*) ;; *) EMU="$DIR/$EMU" ;; esac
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

# A script that hangs must fail its test, not stop the run.
LIMIT_RUN=""
command -v timeout >/dev/null && LIMIT_RUN="timeout 600"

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
    # shellcheck disable=SC2086 # $args is a list
    OUT="$(cd "$WORK" && $LIMIT_RUN "$EMU" --headless --silent --model=$RUN_MODEL --rom="$RUN_ROM" \
        --dbg-script="$script" $args </dev/null 2>&1)"
    RC=$?
}

# run_many <script>...  -> several --dbg-script flags, in order, on the disk
run_many() {
    cp "$DISK" "$WORK/disk.hfs"
    flags=""
    for sc in "$@"; do flags="$flags --dbg-script=$sc"; done
    # shellcheck disable=SC2086 # $flags is a list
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
    run "$script" "$disk"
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
# Every form `help` shows, one short run each.
# not_taken: the run in $RC and $OUT refused its line, or did not end of itself
# (a timeout, a signal, a sanitizer's stop, which may exit 1)
not_taken() {
    [ "$RC" -eq 2 ] || [ "$RC" -eq 124 ] || [ "$RC" -ge 128 ] ||
        echo "$OUT" | grep -q -e 'Sanitizer:' -e 'runtime error:'
}

command_forms() {
# ── Every form `help` shows is one the debugger takes ──
# Each usage line of each `help <command>` has an example here; a new or changed
# line fails until it has one.  An example is run as a script of its own and
# must not be refused (status 2) or crash.  No example: run by test/debugger_smoke.sh.
cat > "$WORK/forms" <<'FORMS'
run|
continue|
step [N]|step 2
stepi [N]|stepi 2
next [N]|next 2
finish|
until <addr>|
break <location> [if <cond>]|break $400100 if d0 == 0
tbreak <location> [if <cond>]|tbreak $400100 if d0 == 0
delete [id]|delete
disable <id>|break $400100\ndisable 1
enable <id>|break $400100\nenable 1
watch <addr> [len] [if val <op> <value>]|watch $100 4 if val == 1
rwatch <addr> [len] [if val <op> <value>]|rwatch $100 4 if val == 1
awatch <addr> [len] [if val <op> <value>]|awatch $100 4 if val == 1
commands <id>|
ignore <id> <count>|break $400100\nignore 1 2
x[/FMT] <addr>|x/4wx $100
print <expr>|print $100 + 4
set <target> = <value>|set *$200.l = $1234
set <setting> <value>|set confirm on
show [<name>]|show default-timeout
find <start> <end> <pattern>|find $400000 $400100 4E ?? "a"
disas <start> [<end> | +<len>]|disas $400000 +16
trace <traps|insn|io> <on|off|names...>|trace traps off
diag [<subsystem> <on|off>]|diag scsi on
info|info reg\ninfo script\ninfo text 2
log "message"|log "hello"
log [N]|log 2
log grep <pattern>|log grep x
log file <path>|log file forms.log
log file off|log file off
log file|log file
backtrace|backtrace
help [command]|help wait
source <path>|source empty.dbg
quit|quit
exit [code]|exit 0
drive mount <path>|drive mount .
drive unmount <slot>|drive mount .\ndrive unmount 0
drive list|drive list
showtext [on|off]|showtext on
screenshot <filename>|screenshot form.png
wait text "pattern" [timeout] [recent [window]]|wait text "x" 1ms recent 1s
wait screen "ref.png" [timeout] [pct]|screenshot ref.png\nwait screen "ref.png" 1s 90
wait for <duration>|wait for 5ms
wait off [timeout]|wait off 1ms
wait <addr|symbol> [timeout]|wait $400000 1ms
wait trap <name> [timeout]|wait trap GetNextEvent 1ms
expect text "pattern" [timeout] [recent [window]]|expect text "x" 1ms recent 1s
expect screen "ref.png" [timeout] [pct]|screenshot ref.png\nexpect screen "ref.png" 1s 90
if text "pattern" [recent [window]] then <command> [else <command>]|if text "x" recent 1s then log "a" else log "b"
on text "pattern" [once] do <command>|on text "x" once do log "a"
on list|on list
on clear|on clear
clear text|clear text
timeout <duration>|timeout 5s
fail ["message"]|
type "text"|type "a"
key <keyspec> [hold <duration>]|key cmd-s hold 5ms
clearkeys|clearkeys
launch "path" [timeout]|launch "Disk:App" 1ms
exittoshell|exittoshell
shutdown|shutdown
click button "title"|click button "OK"
click <x> <y>|click 10 10
click <x> <y> hold <duration>|click 10 10 hold 100ms
drag <x1> <y1> <x2> <y2> [hold <duration>]|drag 10 10 20 20 hold 100ms
move <x> <y>|move 10 10
mousedown [<x> <y>]|mousedown 10 10
mouseup|mouseup
dialog|dialog
debugger|
FORMS
: > "$WORK/empty.dbg"
{ echo help; echo exit 0; } > "$WORK/help.dbg"
run "$WORK/help.dbg"
names=$(echo "$OUT" | sed -n 's/^  \([a-z]*\)[ (].*/\1/p')
names="$names timeout" # an old spelling, not listed by `help`
: > "$WORK/all.dbg"
for c in $names; do echo "help $c" >> "$WORK/all.dbg"; done
echo exit 0 >> "$WORK/all.dbg"
run "$WORK/all.dbg"
shown=0
bad=""
# `screenshot <name>` writes into MAXIVMAC_OUT_DIR, a reference is read from
# where the run is: the same folder for these.
out_dir="$MAXIVMAC_OUT_DIR"
MAXIVMAC_OUT_DIR="$WORK"
for c in $names; do
    lines=$(echo "$OUT" | grep -E "^$c([ /[]|\[|$)")
    [ -n "$lines" ] || bad="$bad
  $c: help shows no usage line"
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        shown=$((shown + 1))
        case "$line" in "info <"*) line=info ;; esac
        entry=$(awk -v l="$line" 'index($0, l "|") == 1 { print substr($0, length(l) + 2); f = 1; exit }
            END { if (!f) print "?" }' "$WORK/forms")
        if [ "$entry" = "?" ]; then bad="$bad
  no example for: $line"; continue; fi
        [ -n "$entry" ] || continue
        printf '%b\nexit 0\n' "$entry" > "$WORK/form.dbg"
        saved="$OUT"
        run "$WORK/form.dbg"
        ! not_taken || bad="$bad
  refused or broke ($RC): $line -> $(echo "$OUT" | tail -2)"
        OUT="$saved"
    done <<LINES
$lines
LINES
done
MAXIVMAC_OUT_DIR="$out_dir"
if [ -z "$bad" ] && [ "$shown" -ge 70 ]; then pass "every form help shows is taken ($shown)"
else fail "every form help shows is taken" "$shown forms$bad"; fi
}

# ── Every example and key name in the two scripting documents is taken ──
# Each script line of a fenced block (in a session, each `(dbg)` line) runs on
# its own, with its times cut to 1ms; it may time out or fail, but must not be
# refused (status 2).  Lines showing syntax (<x>, [x]) are `help`'s, above.
doc_lines() {
    awk '/^```/ { if (f) f = 0; else { f = 1; session = 0; n = 0 }; next }
         f && /^\(dbg\) / { session = 1; print substr($0, 7); next }
         f && !session { print }' "$1" |
        sed 's/[[:space:]]*#[[:space:]].*$//' | grep -v '<\| \[' |
        awk -v names=" $(printf '%s' "$2" | tr '\n' ' ') " '$1 != "" && index(names, " " $1 " ")'
}
doc_examples() {
    bad=""
    taken=0
    : > "$WORK/other.dbg"
    out_dir="$MAXIVMAC_OUT_DIR"
    MAXIVMAC_OUT_DIR="$WORK"
    keys=$(sed -n '/Special keys:/,/^$/p' "$DIR/docs/features/SCRIPTING.md" | grep -o '`[^`]*`' |
        tr -d '`')
    # `f1`–`f12`: a range stands for every key in it
    last=$(echo "$keys" | sed -n 's/^f\([0-9]*\)$/\1/p' | tail -1)
    i=1
    while [ "$i" -le "${last:-0}" ]; do keys="$keys f$i"; i=$((i + 1)); done
    for doc in SCRIPTING DEBUGGER; do
        doc_lines "$DIR/docs/features/$doc.md" "$1" > "$WORK/doc.lines"
        [ "$doc" != SCRIPTING ] || for k in $keys; do echo "key $k"; done >> "$WORK/doc.lines"
        while IFS= read -r line; do
            before=""
            taken=$((taken + 1))
            # A breakpoint's commands are typed, a script is refused them
            case "$line" in
            commands*)
                OUT="$(cd "$WORK" && printf 'break $400100\nbreak $400102\n%s\nend\nquit\n' "$line" |
                    $LIMIT_RUN "$EMU" --headless --silent --model=MacPlus --rom="$ROM" --debugger 2>&1)"
                echo "$OUT" | grep -q "Enter commands for breakpoint" || bad="$bad
  $doc.md: $line"
                continue
                ;;
            esac
            case "$line" in
            # these name what an earlier line of the session made
            delete* | disable* | enable* | ignore*)
                before='break $400100\nbreak $400102\n' ;;
            "wait screen"* | "expect screen"* | "break screen"*) before='screenshot reference.png\n' ;;
            # without a stop of its own this would run for ever
            run | continue | c | finish | "until "*) before='break #100000\n' ;;
            esac
            short=$(printf '%s\n' "$line" | sed 's/\([ ]\)[0-9][0-9]*s\( \|$\)/\11ms\2/g')
            # a wait with no time of its own gives up at once, too
            { printf 'set default-timeout 100ms\n'; printf '%b' "$before"; printf '%s\n' "$short" "exit 0"; } > "$WORK/doc.dbg"
            run "$WORK/doc.dbg"
            ! not_taken || bad="$bad
  $doc.md: $line ($RC) -> $(echo "$OUT" | grep -m1 -B1 FAIL | head -1)"
        done < "$WORK/doc.lines"
    done
    MAXIVMAC_OUT_DIR="$out_dir"
    if [ -z "$bad" ] && [ "$taken" -ge 100 ]; then pass "every example of the scripting documents is taken ($taken)"
    else fail "every example of the scripting documents is taken" "$taken lines$bad"; fi
}

summary() {
    echo ""
    echo "PASS: $PASS  FAIL: $FAIL  SKIP: $SKIP"
    [ -z "$SKIPPED" ] || echo "Not run:$SKIPPED"
    [ "$FAIL" -eq 0 ]
}

# A breakpoint's own commands: all of them run, one may delete the breakpoint,
# and one may set the guest going again.
breakpoint_commands() {
    for case in \
        'break $400042\ncommands 1\nhelp step\ndelete 1\nhelp info\nend\nrun\nquit\n' \
        'break $400042\nbreak $400050\ncommands 1\ncontinue\nend\ncommands 2\nhelp step\nhelp info\nend\nrun\nquit\n' \
        'break $400042\ncommands 1\nstepi 2\nhelp step\nhelp info\ndelete 1\nend\nrun\nquit\n'; do
        # shellcheck disable=SC2059 # the case is the format
        OUT="$(cd "$WORK" && printf "$case" |
            ${LIMIT_RUN:+timeout 60} "$EMU" --headless --silent --model=MacPlus --rom="$ROM" --debugger 2>&1)"
        RC=$?
        if [ "$RC" -eq 0 ] && echo "$OUT" | grep -q 'step \[N\]' && echo "$OUT" | grep -q 'info <break'; then
            pass "a breakpoint's commands all run: $case"
        else
            fail "a breakpoint's commands all run: $case" "exit $RC: $(echo "$OUT" | tail -4)"
        fi
    done
    # nothing runs once the guest is set going for good, and that is said
    OUT="$(cd "$WORK" && printf 'break $400042\nbreak $400050\ncommands 1\ncontinue\nhelp step\nend\nrun\nquit\n' |
        ${LIMIT_RUN:+timeout 60} "$EMU" --headless --silent --model=MacPlus --rom="$ROM" --debugger 2>&1)"
    if echo "$OUT" | grep -q "nothing may follow"; then
        pass "a command after continue is refused, not dropped"
    else
        fail "a command after continue is refused, not dropped" "$(echo "$OUT" | tail -4)"
    fi
}

# A time too long to add to "now" must not wrap round into the past: the wait is
# still going when the breakpoint, far later than the wrap, is reached.
long_times() {
    OUT="$(printf 'break $400050\nwait for 18446744073709551615\nquit\n' |
        ${LIMIT_RUN:+timeout 60} "$EMU" --headless --silent --model=MacPlus --rom="$ROM" --debugger 2>&1)"
    RC=$?
    if [ "$RC" -eq 0 ] && echo "$OUT" | grep -qE 'Waiting 1,?152,?921'; then
        echo "PASS  a very long wait is cut short, not wrapped"
        PASS=$((PASS + 1))
    else
        echo "FAIL  a very long wait is cut short, not wrapped (exit $RC): $OUT"
        FAIL=$((FAIL + 1))
    fi
}

# At the prompt too, text with a character no key types is not half typed.
untypable() {
    OUT="$(printf 'type "ab\342\234\223"\nquit\n' |
        ${LIMIT_RUN:+timeout 60} "$EMU" --headless --silent --model=MacPlus --rom="$ROM" --debugger 2>&1)"
    if echo "$OUT" | grep -q 'no key types' && ! echo "$OUT" | grep -q 'type "ab.*"$'; then
        echo "PASS  text with an untypable character is not typed at all"
        PASS=$((PASS + 1))
    else
        echo "FAIL  text with an untypable character is not typed at all: $OUT"
        FAIL=$((FAIL + 1))
    fi
}

# Numbers at the edge of 32 bits: none may be cut short or send a loop round.
big_numbers() {
    OUT="$(printf 'find $FFFFFFF0 $FFFFFFFF DEADBEEF\nbreak #5000000000\ndelete 4294967297\nquit\n' |
        ${LIMIT_RUN:+timeout 60} "$EMU" --headless --silent --model=MacPlus --rom="$ROM" --debugger 2>&1)"
    RC=$?
    if [ "$RC" -eq 0 ] && echo "$OUT" | grep -q 'instruction #5000000000' &&
        echo "$OUT" | grep -q 'with id 4294967297'; then
        echo "PASS  numbers past 32 bits are taken as written"
        PASS=$((PASS + 1))
    else
        echo "FAIL  numbers past 32 bits are taken as written (exit $RC): $OUT"
        FAIL=$((FAIL + 1))
    fi
}

# Never a false 0: every option that can end a run from outside, each under a
# script that has not ended (status 5, the option and the line named) and under
# one that has (status 0).
cut_short() {
    printf 'wait for 60s\nfail "never reached"\n' >"$WORK/owing.dbg"
    printf 'wait for 60s\n' >"$WORK/pause.dbg" # its last line is still running
    printf 'exit 0\n' >"$WORK/ended.dbg"
    (cd "$WORK" && $LIMIT_RUN "$EMU" --headless --silent --model=MacPlus --rom="$ROM" \
        --record="$WORK/cut.rec" --max-instructions=200000 </dev/null >/dev/null 2>&1)
    for opt in trace trace-cpu record verify log-count; do
        case "$opt" in
        verify) flags="--verify=$WORK/cut.rec" ;;
        log-count) flags="--log-count=1000" ;;
        *) flags="--$opt=$WORK/cut.out --max-instructions=200000" ;;
        esac
        for sc in owing pause ended; do
            want=5 pat="did not finish: --$opt ended the run"
            [ $sc != ended ] || { want=0 pat="Exiting with code 0"; }
            # shellcheck disable=SC2086 # $flags is a list
            OUT="$(cd "$WORK" && $LIMIT_RUN "$EMU" --headless --silent --model=MacPlus --rom="$ROM" \
                --dbg-script="$WORK/$sc.dbg" $flags </dev/null 2>&1)"
            RC=$?
            if [ "$RC" -eq $want ] && echo "$OUT" | grep -q -e "$pat" &&
                { [ $sc = ended ] || echo "$OUT" | grep -q "at .*$sc.dbg:"; }; then
                pass "--$opt, script $sc: exit $want"
            else
                fail "--$opt, script $sc: exit $want" "exit $RC"
                echo "$OUT" | tail -4
            fi
        done
    done
}

# MAXIVMAC_SCRIPT_PART=commands: only the above, each command of the debugger
# once.  For builds too slow for the whole file (CI's sanitizer build).
if [ "${MAXIVMAC_SCRIPT_PART:-}" = commands ]; then
    command_forms
    breakpoint_commands
    long_times
    untypable
    big_numbers
    cut_short
    summary
    exit
fi

expect "default-timeout 100ms is 0.100 s"  units_timeout.dbg     4 "expired after 0.100 s emulated"
printf 'set default-timeout 10s\nshow default-timeout\nexit 4\n' > "$WORK/show_time.dbg"
expect "show gives the default timeout as a time" "$WORK/show_time.dbg" 4 "(10.000 s)"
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
# refused <status> <line> <text its message has>
refused() {
    printf '# line 1\n%s\nexit 0\n' "$2" > "$WORK/refused.dbg"
    run "$WORK/refused.dbg"
    if [ "$RC" -eq "$1" ] && echo "$OUT" | grep -q -F -e "at $WORK/refused.dbg:2: " &&
        echo "$OUT" | grep -q -F -e "$3"; then
        pass "refused with $1: $2"
    else
        fail "refused with $1: $2" "exit $RC, wanted '$3': $(echo "$OUT" | grep -B2 -A2 FAIL | tr '\n' ' ')"
    fi
}

refused 2 'set no-such-setting 1' 'the settings, which need none'
refused 2 'set default-timeout soon' "Expected number or duration for 'default-timeout'"
refused 2 'show no-such-setting' "Unknown setting 'no-such-setting'"
refused 2 'launch' 'Usage: launch'
refused 2 'break' 'Break on power-off'
refused 2 'break NoSuchSymbol' "Cannot resolve 'NoSuchSymbol'"
refused 2 'tbreak NoSuchSymbol' "Cannot resolve 'NoSuchSymbol'"
refused 2 'watch NoSuchSymbol' "Cannot resolve 'NoSuchSymbol'"
refused 2 'until NoSuchSymbol' "Cannot resolve 'NoSuchSymbol'"
refused 2 'break screen "no-such.png"' "cannot load reference PNG 'no-such.png'"
refused 2 'source "no-such-file.dbg"' "cannot source 'no-such-file.dbg'"
refused 2 'source no-such-file.dbg' "unexpected '-such-file.dbg'"
refused 2 'source' 'Usage: source <path>'
refused 2 'print nosuchthing' "unknown symbol 'nosuchthing'"
refused 2 'trace traps NoSuchTrap' 'unknown trap: NoSuchTrap'
refused 2 'info nosuchthing' "Unknown info sub-command 'nosuchthing'"
refused 2 'info nosuchthing' "Available: break, reg, trace, traps, globals, types, symbol, insn, via, scrap, console, script, keys, text"
refused 2 'exit soon' 'Usage: exit [status]'
refused 2 'wait ?' 'duration/timeout:'
refused 2 'frobnicate now' "Unknown command 'frobnicate'"
refused 2 'type "snow ☃"' 'no key types one of the characters'
refused 1 'delete 99' 'No breakpoint/watchpoint with id 99'
# A number past 32 bits is refused, not cut short to another one.
for LINE in 'ignore 4294967297 2' 'ignore 1 5000000000' 'commands 4294967297' 'break $1FFFFFFFF' \
    'watch $100000200' 'wait $100400100' 'until $100400100'; do
    refused 2 "$LINE" 'is not a number from 0 to 4294967295'
done
refused 2 'print $100000000' 'does not fit 32 bits'
# A device is not memory: a read of the serial chip or the VIA would change it.
refused 2 'print ($EFE1FE).b' 'not memory: $00EFE1FE'
refused 2 'print ($9FFFF8).b' 'not memory: $009FFFF8'
printf 'x/2xb $EFE1FE\nx/1xw $9FFFF8\nx/s $EFE1FE\nx/1i $EFE1FE\nx/t $EFE1FE Rect\nexit 0\n' >"$WORK/device.dbg"
run "$WORK/device.dbg"
if [ "$RC" -eq 0 ] && [ "$(echo "$OUT" | grep -c 'not memory')" -ge 5 ]; then
    pass "examine reads no device"
else
    fail "examine reads no device" "exit $RC: $(echo "$OUT" | tail -12 | tr '\n' ' ')"
fi
refused 2 'x/8bb 0x174' 'as in x/8bx'
refused 2 'drive mount /no/such/directory' "unexpected 'no/such/directory'"
refused 1 'drive mount "/no/such/directory"' 'mount failed'
refused 1 'log file "/no/such/directory/x.log"' 'for writing'
# Under a plain file: missing directories are made, and root may make any.
: > "$WORK/plain-file"
refused 1 "screenshot \"$WORK/plain-file/x.png\"" 'failed to save screenshot'

# Nothing runs after a breakpoint's commands have set the guest going for good.
printf 'shutdown\nexittoshell\n' > "$WORK/guestcmd.dbg"
expect "a second guest command before the first is taken fails" "$WORK/guestcmd.dbg" 1 "guest has not yet taken"
printf 'shutdown\n' > "$WORK/guestcmd.dbg"
expect "a guest command nobody took fails"  "$WORK/guestcmd.dbg" 1 "script did not finish"
expect "and says which command it was"     "$WORK/guestcmd.dbg" 1 'at .*guestcmd.dbg:1: shutdown'

# Typed at the prompt, the same mistake only prints: the session goes on.
printf 'exit 7\n' > "$WORK/typed.in"
printf 'set showtext maybe\nbreak NoSuchSymbol\n' | cat - "$WORK/typed.in" > "$WORK/typed2.in"
OUT="$(cd "$WORK" && "$EMU" --headless --silent --debugger --model=MacPlus --rom="$ROM" < "$WORK/typed2.in" 2>&1)"; RC=$?
if [ "$RC" -eq 7 ] && echo "$OUT" | grep -q "Cannot resolve"; then pass "the prompt forgives what a script may not"; else fail "the prompt forgives what a script may not" "exit $RC"; fi

# `debugger` hands over to the prompt.  With no one there, what is left of the
# script has not run, and that is not a success.
printf 'debugger\nfail "never reached"\n' > "$WORK/debugger.dbg"
expect "lines left behind by debugger fail the run" "$WORK/debugger.dbg" 1 "script did not finish"
expect "and names the first line not run"  "$WORK/debugger.dbg" 1 'at .*debugger.dbg:2: fail'
# An empty pattern matches anything, so it is a mistake wherever one is read.
for LINE in 'if text "" then exit 0' 'on text "" do exit 0' 'break text ""' 'wait text ""' \
    'expect text ""' 'click button ""'; do
    printf '%s\n' "$LINE" > "$WORK/empty.dbg"
    expect "an empty pattern is refused: $LINE"  "$WORK/empty.dbg" 2 'bad script command\|Usage:'
done
printf 'on text "x" do wait for 1s\n' > "$WORK/handler.dbg"
expect "a handler may not wait, and the error lists what it may" "$WORK/handler.dbg" 2 \
    "'wait' cannot run from a handler; use one of .*key.*launch.*shutdown"
printf 'log "all of it"\ndebugger\n' > "$WORK/debugger.dbg"
expect "debugger on the last line leaves nothing behind" "$WORK/debugger.dbg" 0 "all of it"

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
printf 'wait for 1s\nif text "none such" then exit 1 else stepi\nexit 7\n' > "$WORK/step_if.dbg"
expect "and after one inside an if" "$WORK/step_if.dbg" 7 "Exiting with code 7"
printf 'wait for 1s\nstepi\n' > "$WORK/step_last.dbg"
expect "a step on the last line ends the script" "$WORK/step_last.dbg" 0 "script completed"

# The memory commands as the debugger's guide writes them.
# shellcheck disable=SC2016 # $ is the debugger's hexadecimal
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

printf 'disas $FFFFFFF0 $FFFFFFFF\n' > "$WORK/top.dbg"
OUT="$(cd "$WORK" && ${LIMIT_RUN:+timeout 60} "$EMU" --headless --silent --model=MacPlus --rom="$ROM" \
    --dbg-script="$WORK/top.dbg" 2>&1 | head -200)"
if echo "$OUT" | grep -q "script completed"; then
    pass "disas ends at the top of the address space"
else
    fail "disas ends at the top of the address space" "it did not stop"
fi

# A wait that runs out: lines piped to the prompt have only the exit status to
# tell them; a person at a terminal gets the prompt back.
printf 'wait text "never" 1s\nexit 7\n' > "$WORK/late.in"
(cd "$WORK" && ${LIMIT_RUN:+timeout 60} "$EMU" --headless --silent --debugger --model=MacPlus \
    --rom="$ROM" < "$WORK/late.in" > /dev/null 2>&1); RC=$?
if [ "$RC" -eq 4 ]; then pass "a piped wait that runs out exits 4"; else fail "a piped wait that runs out exits 4" "exit $RC"; fi
if command -v python3 > /dev/null; then
    (cd "$WORK" && ${LIMIT_RUN:+timeout 60} python3 -I -c '
import os, subprocess, sys
top, bottom = os.openpty()
p = subprocess.Popen(sys.argv[1:], stdin=bottom, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.write(top, open("late.in", "rb").read())
sys.exit(p.wait())
' "$EMU" --headless --silent --debugger --model=MacPlus --rom="$ROM"); RC=$?
    if [ "$RC" -eq 7 ]; then
        pass "at a terminal the prompt comes back after a wait that runs out"
    else
        fail "at a terminal the prompt comes back after a wait that runs out" "exit $RC"
    fi
else
    skip "at a terminal the prompt comes back after a wait that runs out" "no python3"
fi

# ── Needs a bootable disk ──────────────────────────────
expect "boot to Finder"                    boot_wait.dbg         0 "text match" disk
expect "a timed out wait exits 4"          must_timeout.dbg      4 "TIMEOUT" disk

# A Disk Copy 4.2 image carries the sum of its data: it must be brought up to
# date however the run ends, here by a script coming to its end.
name="a Disk Copy image's checksum is right after a script's run"
if [ -f "$DISK" ] && command -v python3 > /dev/null; then
    cat > "$WORK/dc42.py" <<'PY'
import struct, sys
def total(data):
    s = 0
    for (w,) in struct.iter_unpack(">H", data):
        s = (s + w) & 0xFFFFFFFF
        s = (s >> 1) | ((s & 1) << 31)
    return s
if sys.argv[1] == "wrap":
    data = open(sys.argv[2], "rb").read()
    head = bytearray(84)
    head[:5] = b"\x04test"
    struct.pack_into(">IIIIBBH", head, 64, len(data), 0, 0, 0, 0, 0x22, 0x100)
    open(sys.argv[3], "wb").write(head + data)
else:
    image = open(sys.argv[2], "rb").read()
    size, = struct.unpack_from(">I", image, 64)
    sys.exit(struct.unpack_from(">I", image, 72)[0] != total(image[84:84 + size]))
PY
    python3 -I "$WORK/dc42.py" wrap "$DISK" "$WORK/sum.image"
    (cd "$WORK" && ${LIMIT_RUN:+timeout 600} "$EMU" --headless --silent --model=MacPlus --rom="$ROM" \
        --dbg-script="$SCRIPTS/boot_wait.dbg" "$WORK/sum.image" > "$WORK/sum.out" 2>&1); RC=$?
    if [ "$RC" -eq 0 ] && python3 -I "$WORK/dc42.py" check "$WORK/sum.image"; then
        pass "$name"
    else
        fail "$name" "exit $RC or the header's checksum is stale"
    fi
else
    skip "$name" "disk $DISK or python3 not found"
fi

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
    for name in "a reset with the disk still in boots from it again" \
        "a Mac that switches off before the script ends fails"; do
        skip "$name" "Mac II ROM $ROM_II not found (set MAXIVMAC_TEST_ROM_II)"
    done
fi

expect "open File menu" menu_open.dbg 0 "script completed" disk
if [ -f "$MAXIVMAC_OUT_DIR/menu_open.png" ] && [ -f "$MAXIVMAC_OUT_DIR/menu_desktop.png" ]; then
    if cmp -s "$MAXIVMAC_OUT_DIR/menu_open.png" "$MAXIVMAC_OUT_DIR/menu_desktop.png"; then
        fail "menu screenshot differs from desktop" "images identical (menu did not open)"
    else
        pass "menu screenshot differs from desktop"
    fi
    # Determinism: an identical second run must give identical pixels.
    mv "$MAXIVMAC_OUT_DIR/menu_open.png" "$WORK/first_menu.png"
    run menu_open.dbg disk
    if [ "$RC" -eq 0 ] && cmp -s "$WORK/first_menu.png" "$MAXIVMAC_OUT_DIR/menu_open.png"; then
        pass "identical runs give identical screenshots"
    else
        fail "identical runs give identical screenshots" "exit $RC, or screenshots differ"
    fi
else
    for name in "menu screenshot differs from desktop" "identical runs give identical screenshots"; do
        if [ -f "$DISK" ]; then fail "$name" "no menu screenshots were written"
        else skip "$name" "no menu screenshots (they need the disk $DISK)"; fi
    done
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
            OUT="$(cd "$WORK" && "$EMU" --headless --silent --model=MacSE --rom="$ROM_SE" $flag \
                --dbg-script="$SCRIPTS/boot_wait.dbg" "$WORK/odd.hfs" 2>&1)"; RC=$?
            n="$(echo "$OUT" | grep -c '^odd access: ')"
            if [ "$RC" -ne 0 ]; then fail "$name" "exit $RC"
            elif [ -n "$flag" ] && [ "$n" -gt 0 ]; then pass "$name"
            elif [ -z "$flag" ] && [ "$n" -eq 0 ]; then pass "$name"
            else fail "$name" "$n reports"; fi
        done
    else
        skip "odd accesses are reported only when asked for" "disk $DISK not found"
    fi
    # The debugger's own read of an odd address is not the guest's.
    name="the debugger's odd reads are not reported"
    printf 'x/1w $400001\nx/1l $400001\nexit 0\n' > "$WORK/oddx.dbg"
    OUT="$(cd "$WORK" && ${LIMIT_RUN:+timeout 60} "$EMU" --headless --silent --model=MacSE --rom="$ROM_SE" \
        --report-odd-access --dbg-script="$WORK/oddx.dbg" 2>&1)"; RC=$?
    if [ "$RC" -eq 0 ] && echo "$OUT" | grep -q '^\$00400001:' && ! echo "$OUT" | grep -q '^odd access: '; then
        pass "$name"
    else fail "$name" "exit $RC: $(echo "$OUT" | grep -m2 'odd access')"; fi
    RUN_MODEL=MacPlus; RUN_ROM="$ROM"
else
    for name in "Mac SE: Restart boots from the same disk again" \
        "odd accesses are reported only when asked for (no option)" \
        "odd accesses are reported only when asked for (--report-odd-access)"; do
        skip "$name" "SE ROM $ROM_SE not found (set MAXIVMAC_TEST_ROM_SE)"
    done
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
if [ -f "$DISK" ]; then
    run on_handler.dbg disk
    # listed once, before it has fired; not again
    if [ "$(echo "$OUT" | grep -c '^ *1: on text')" -eq 1 ]; then pass "on text once is removed when it has fired"; else fail "on text once is removed when it has fired" "handler 1 still listed"; fi
else
    skip "on text once is removed when it has fired" "disk $DISK not found"
fi
expect "a failing handler names its on line"        on_fail.dbg         1 "on_fail.dbg:3" disk
expect "a handler that would wait is rejected"      on_bad_wait.dbg     2 "cannot run from a handler"

# Key timing: a polling program (the KeyMap low-memory global) must see the key.
keymap_after() { echo "$OUT" | grep -A1 "$1" | tail -1; }
if [ -f "$DISK" ]; then
    run key_hold.dbg disk
    held="$(keymap_after 'KeyMap while a is held')"; released="$(keymap_after 'KeyMap after release')"
    case "$held" in *'174: 01 00 '*) ok=1 ;; *) ok=0 ;; esac
    case "$released" in *'174: 00 00 00 00 00 00 00 00'*) ;; *) ok=0 ;; esac
    if [ "$RC" -eq 0 ] && [ "$ok" -eq 1 ]; then pass "key hold: KeyMap shows the key while held"; else fail "key hold: KeyMap shows the key while held" "held: $held; released: $released"; fi
    run key_plain_poll.dbg disk
    during="$(keymap_after 'KeyMap during a plain key press')"
    after="$(keymap_after 'KeyMap afterwards')"
    case "$during/$after" in *'174: 01 00 '*/*'174: 00 00 00 00'*) pass "plain key lasts long enough to be polled" ;; *) fail "plain key lasts long enough to be polled" "during: $during; after: $after" ;; esac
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
        fail "source keeps the lines after a wait" "exit $RC; $(cd "$MAXIVMAC_OUT_DIR" && echo *)"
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

# ── The recorder's options work however the machine was described ──
printf 'name = t\nmodel = MacPlus\n' > "$WORK/plus.mac"
printf 'wait for 500ms\nexit 0\n' > "$WORK/some.dbg" # something to record
for opt in trace trace-cpu record; do
    name="--$opt beside a .mac file writes its file"
    rm -f "$WORK/mac.out"
    OUT="$(cd "$WORK" && $LIMIT_RUN "$EMU" --headless --silent --rom="$ROM" --dbg-script="$WORK/some.dbg" \
        --$opt="$WORK/mac.out" "$WORK/plus.mac" </dev/null 2>&1)"; RC=$?
    if [ "$RC" -eq 0 ] && [ -s "$WORK/mac.out" ]; then pass "$name"
    else fail "$name" "exit $RC, no file"; echo "$OUT" | tail -5; fi
done

# A tick at full speed ends, so that timeouts still come.
printf 'timeout 2s\nwait text "never drawn"\nexit 0\n' > "$WORK/never.dbg"
name="a wait times out at --speed=max"
OUT="$(cd "$WORK" && ${LIMIT_RUN:+timeout 120} "$EMU" --headless --silent --speed=max --model=MacPlus --rom="$ROM" \
    --dbg-script="$WORK/never.dbg" </dev/null 2>&1)"; RC=$?
if [ "$RC" -eq 4 ]; then pass "$name"; else fail "$name" "exit $RC, wanted 4"; fi

# A recording carries the speed it was made at, and is verified at it.
name="a recording made at --speed=0 verifies"
(cd "$WORK" && $LIMIT_RUN "$EMU" --silent --headless --model=MacPlus --rom="$ROM" --speed=0 \
    --record="$WORK/speed.rec" --max-instructions=200000 </dev/null >"$WORK/rec.out" 2>&1)
OUT="$(cd "$WORK" && $LIMIT_RUN "$EMU" --silent --headless --rom="$ROM" \
    --verify="$WORK/speed.rec" </dev/null 2>&1)"; RC=$?
if [ "$RC" -eq 0 ] && [ "$(od -An -j28 -N1 -tu1 "$WORK/speed.rec" | tr -d ' ')" = 0 ]; then pass "$name"
else fail "$name" "exit $RC"; echo "$OUT" | tail -5; fi

# ── Every option, given no value, an empty one, a wrong one or two ──
LIMIT=""
command -v timeout >/dev/null && LIMIT="timeout 60"
# usage <text> <args>...  -> status 2 and an "Error:" line naming <text>.
# The command line is a good one (model, ROM, a script that exits 0) apart from
# <args>, so only the fault in them can be the reason for the refusal.
usage() {
    pat="$1"; shift
    name="usage error: $*"
    case " $* " in *" --rom "* | *" --rom="*) ;; *) set -- --rom="$ROM" "$@" ;; esac
    case " $* " in *" --model"* | *".mac "*) ;; *) set -- --model=MacPlus "$@" ;; esac
    # a mistake that is let through would run for ever, so there is a limit
    OUT="$(cd "$WORK" && $LIMIT "$EMU" --headless --silent --dbg-script="$WORK/noop.dbg" "$@" </dev/null 2>&1)"; RC=$?
    if [ "$RC" -eq 2 ] && echo "$OUT" | grep "Error" | grep -q -F -e "$pat"; then
        pass "$name"
    else
        fail "$name" "exit $RC, no error with '$pat': $(echo "$OUT" | grep -m2 -i error)"
    fi
}
boot "the line usage() adds its faults to is a good one" 0 "Exiting with code 0"

# name | a good value | a wrong value ("-": any text is accepted here) | what
# the refusal of the wrong value says
OPTION_ROWS='
--model|MacSE|MacPluss|unknown model '\''MacPluss'\''
--ram|4M|banana|--ram:
--speed|1|fast|--speed:
--screen|512x342|wide|--screen:
--scale|2|0|--scale: need a number
--log-start|1|x|--log-start: need a number
--log-count|1|x|--log-count: need a number
--snapshot-interval|1|x|--snapshot-interval: need a number
--max-instructions|1|x|--max-instructions: need a number
--rom|x.rom|-
--romdir|x|-
--title|x|-
--diag|scsi|bogus|unknown diag subsystem '\''bogus'\'' (all, or extfs,clip
--serial-a|pty|lopback|unknown serial mode '\''lopback'\''
--serial-b|pty|lopback|unknown serial mode '\''lopback'\''
--trace|x|-
--trace-cpu|x|-
--record|x|-
--verify|x|-
--dbg-script|x.dbg|-
--shared|.|-
--eth|none|slrip|--eth=slrip:
--eth-mac|02:00:00:aa:bb:cc|nonsense|bad --eth-mac '\''nonsense'\''
--eth-latency|1ms|fast|latency
--net-redir|tcp:8080:10.0.2.15:80|tcp:nonsense|bad --net-redir '\''tcp:nonsense'\''
--slip-redir|tcp:8080:10.0.2.15:80|tcp:nonsense|bad --net-redir
--scsi0|none|disk|--scsi0: unknown SCSI target
--scsi1|none|disk|--scsi1:
--scsi2|none|disk|--scsi2:
--scsi3|none|disk|--scsi3:
--scsi4|none|disk|--scsi4:
--scsi5|none|disk|--scsi5:
--scsi6|none|daynaport,bogus|--scsi6:
'
FLAGS='--fullscreen --headless --silent --trace-traps --report-odd-access --debugger --disk-snapshot --help'

printf '%s\n' "$OPTION_ROWS" > "$WORK/options.txt"
while IFS='|' read -r opt good bad says; do
    [ -n "$opt" ] || continue
    usage "$opt needs a value" "$opt"
    usage "$opt needs a value" "$opt="
    [ "$bad" = - ] || usage "$says" "$opt=$bad"
    case "$opt" in
        --dbg-script | --shared | --net-redir | --slip-redir) ;; # may be repeated
        *) usage "$opt is given twice" "$opt=$good" "$opt=$good" ;;
    esac
done < "$WORK/options.txt"
for flag in $FLAGS; do
    usage "$flag takes no value" "$flag=1"
done

# The table above and the documents cover every option --help lists.
ALL="$("$EMU" --help 2>/dev/null | sed -n 's/^  \(-h, \)\{0,1\}\(--[a-z][a-z-]*\).*/\2/p' | sed 's/^--scsi$/--scsi0/')"
untested=""; undocumented=""
for opt in $ALL; do
    case " $FLAGS --debugserver " in *" $opt "*) ;; *) grep -q -e "^$opt|" "$WORK/options.txt" || untested="$untested $opt" ;; esac
    case "$opt" in --scsi0) opt=--scsiN ;; esac
    grep -q -r -e "$opt\\b" "$DIR/README.md" "$DIR/docs" || undocumented="$undocumented $opt"
done
if [ -n "$ALL" ] && [ -z "$untested" ]; then pass "every option of --help is tried above"; else fail "every option of --help is tried above" "not:$untested"; fi
if [ -z "$undocumented" ]; then pass "every option of --help is in the documents"; else fail "every option of --help is in the documents" "not:$undocumented"; fi

usage "--debugserver needs a value" --debugserver=
usage "unknown option '--no-such-option'" --no-such-option
usage "empty argument" ""
usage "only one .mac file" a.mac b.mac
usage "mutually exclusive" --debugger --debugserver
usage "cannot be used together" --trace=a.trc --trace-cpu=b.trc
# A build without libslirp says that first.
# Without it there is also nothing to forward with, at the keyboard too.
case "$("$EMU" --headless --eth=slirp 2>&1)" in
    *"not in this build"*)
        usage "not in this build" --eth=slirp
        usage "needs libslirp" --net-redir=tcp:8080:10.0.2.15:80
        usage "needs libslirp" --scsi4=daynaport --net-redir=tcp:8080:10.0.2.15:80
        case "$("$EMU" --help 2>&1)" in
            *"this build has no libslirp"*) pass "--help says the build has no libslirp" ;;
            *) fail "--help says the build has no libslirp" "it does not" ;;
        esac ;;
    *)
        usage "need a network adapter" --eth=slirp
        usage "--net-redir needs" --net-redir=tcp:8080:10.0.2.15:80 ;;
esac
usage "need a network adapter" --eth-mac=02:00:00:aa:bb:cc
usage "need a network adapter" --eth-latency=1ms
usage "68000 models" --model=MacII --report-odd-access
boot "a trace file that cannot be written ends the run" 3 "cannot open text log" --trace="$WORK/no/such/dir"
usage "--record" --record=a --verify=b
usage "--speed" --verify=b --speed=1
usage "--log-" --log-start=1
usage "--snapshot-interval" --snapshot-interval=1
usage "--max-instructions" --max-instructions=1
usage "does not have that size (1M, 2M, 4M)" --model=MacSE --ram=3M
usage "sub-MB sizes are not supported" --ram=512K
usage "(fixed; --ram cannot change it)" --model=Mac128K --ram=4M
usage "does not have that size (2M, 8M, 32M, 128M)" --model=MacII --ram=4M
usage "option 'key' is given twice" --scsi3=daynaport --eth=hub,key=a,key=b
usage "--eth=hub,key=: " --scsi3=daynaport --eth=hub,key=
usage "bad hub port" --scsi3=daynaport --eth=hub:127.0.0.1:0
usage "needs HOST[:PORT]" --scsi3=daynaport --eth=hub::5555
usage "takes no hostfwd" --scsi3=daynaport --eth=hub,hostfwd=tcp::8080-:80
usage "bad serial mode 'file:tx='" --serial-a=file:tx=
usage "bad serial mode 'file:tx=a,tx=b'" --serial-b=file:tx=a,tx=b

# A .mac file: what is wrong in it, or beside it, ends with status 2.
mac() { printf '%s\n' "$@" > "$WORK/t.mac"; }
mac name=t model=MacPlus
boot_mac="$WORK/t.mac"
usage "--model cannot be used with a .mac file" --model=MacSE "$boot_mac"
usage "--romdir cannot be used with a .mac file" --romdir=. "$boot_mac"
mac name=t model=MacPluss
usage "unknown model 'MacPluss'" "$boot_mac"
mac name=t model=MacPlus model=MacSE
usage "model is given twice" "$boot_mac"
mac name=t model=MacPlus ram=
usage "ram has no value" "$boot_mac"
mac name=t model=MacPlus ram=3M
usage "does not have that size" "$boot_mac"
mac name=t model=MacPlus colour=red
usage "unknown key 'colour'" "$boot_mac"
OUT="$(cd "$WORK" && $LIMIT "$EMU" --headless --silent "$WORK/no-such.mac" </dev/null 2>&1)"; RC=$?
if [ "$RC" -eq 3 ] && echo "$OUT" | grep -q "no-such.mac"; then pass "a .mac file that is not there exits 3"; else fail "a .mac file that is not there exits 3" "exit $RC"; fi
long="$(printf '%0300d' 0).mac"
OUT="$(cd "$WORK" && $LIMIT "$EMU" --headless --silent "$long" </dev/null 2>&1)"; RC=$?
if [ "$RC" -eq 3 ] && echo "$OUT" | grep -q "^Error: "; then pass "a .mac name the system refuses exits 3"; else fail "a .mac name the system refuses exits 3" "exit $RC"; fi

# The default timeout is 60 s of the guest's clock, whatever the model and speed.
# default_timeout <model> <rom> <speed> <text of the "Waiting" line>
default_timeout() {
    name="default timeout on $1 at --speed=$3"
    if [ ! -f "$2" ] || [ ! -f "$DISK" ]; then skip "$name" "no ROM or disk"; return; fi
    printf 'wait text "Welcome"\nexit 0\n' > "$WORK/deftime.dbg"
    cp "$DISK" "$WORK/deftime.hfs"
    OUT="$(cd "$WORK" && $LIMIT "$EMU" --headless --silent --model="$1" --rom="$2" --speed="$3" \
        --dbg-script="$WORK/deftime.dbg" "$WORK/deftime.hfs" </dev/null 2>&1)"; RC=$?
    if [ "$RC" -eq 0 ] && echo "$OUT" | grep -q -F "$4"; then pass "$name"; else
        fail "$name" "exit $RC: $(echo "$OUT" | grep -m1 Waiting)"; fi
}
default_timeout MacPlus "$ROM" 0 "timeout 59.853 s emulated"
default_timeout MacPlus "$ROM" 2 "timeout 239.412 s emulated"
default_timeout MacII "${MAXIVMAC_TEST_ROM_II:-$DIR/data/roms/MacII.ROM}" 0 "timeout 59.853 s emulated"

# ── Every script command, given a wrong, empty or surplus argument ──
while IFS='|' read -r line text; do
    refused 2 "$line" "$text"
done <<'COMMANDS'
run now|unexpected 'now'
continue now|unexpected 'now'
step zero|'zero' is not a number
step 0|'0' is not a number
step 1 2|unexpected '2'
stepi x|'x' is not a number
next x|'x' is not a number
finish now|unexpected 'now'
until|Usage: until <addr>
until 1000 2000|unexpected '2000'
break|Break on power-off
break 1000 whenever|Usage: break <location>
tbreak|Break on power-off
delete 1 2|unexpected '2'
disable x|Usage: disable <id>
enable x|Usage: enable <id>
watch|Usage:  watch <addr>
rwatch|Usage: rwatch <addr>
awatch|Usage: awatch <addr>
commands x|Usage: commands <id>
ignore 1|Usage: ignore <breakpoint-id>
x|Usage: x[/FMT]
print|Usage: print <expr>
print 1 2|unexpected trailing text: '2'
set|Usage: set <target>
set default-timeout 1s 2s|unexpected '2s'
set showtext on off|the settings, which need none
show default-timeout extra|unexpected 'extra'
find|Usage: find <start>
disas 1000 +x|unexpected 'x'
trace maybe|Usage: trace <
diag no-such-subsystem|Unknown subsystem 'no-such-subsystem'
info nothing|Unknown info sub-command 'nothing'
info break extra|unexpected 'extra'
log nonsense|Usage: log "message"
backtrace now|unexpected 'now'
help run extra|unexpected 'extra'
source|Usage: source <path>
source a b|unexpected 'b'
quit now|unexpected 'now'
exit 256|Usage: exit [status]
exit -1|Usage: exit [status]
exit x|Usage: exit [status]
exit 0 1|unexpected '1'
drive sideways|usage: drive mount
drive mount ""|usage: drive mount
showtext on off|unexpected 'off'
screenshot|Usage: screenshot <filename>
screenshot ""|Usage: screenshot <filename>
screenshot "a.png" extra|unexpected 'extra'
wait|duration/timeout:
wait 5x|'5x' is not an address; to wait for a time
wait 1s extra|'1s' is not an address; to wait for a time
wait for 1s extra|unexpected 'extra'
wait for 5x|cannot parse the duration '5x'
wait for off|the duration must be more than 0
wait for 0|the duration must be more than 0
wait for 0t|the duration must be more than 0
key a hold off|the time after 'hold' must be more than 0
wait text "a" recent off|the window after 'recent' must be more than 0
if text "a" recent 0 then log "x"|the window after 'recent' must be more than 0
if text "a" then frobnicate now|cannot run script command: frobnicate
if text "a" then log "x" else frobnicate|cannot run script command: frobnicate
if text "a" then if text "b" then frobnicate|cannot run script command: frobnicate
if text "a" then on text "b" do wait for 1s|cannot run from a handler
set confirm maybe|Expected on/off for 'confirm'
set confirm on off|unexpected 'off'
showtext maybe|Usage: showtext
wait text ""|duration/timeout:
wait text "a" 5x|cannot parse timeout '5x'
wait text "a" 1s extra|unexpected 'extra'
expect text|duration/timeout:
expect screen|duration/timeout:
if|Usage: if text
if text "a"|Usage: if text
on|on list
on text "" log "x"|on list
clear now|Usage: clear text
timeout|Usage: timeout <duration>
timeout 1s 2s|unexpected '2s'
fail "a" "b"|unexpected 'b'
type|Usage: type "text"
type ""|Usage: type "text"
type "a" "b"|unexpected 'b'
key|Usage: key <keyspec>
key nosuchkey|cannot resolve key 'nosuchkey'
key nosuch+a|cannot resolve key 'nosuch+a'
clearkeys now|unexpected 'now'
launch ""|Usage: launch
launch "a" 1s extra|unexpected 'extra'
exittoshell now|unexpected 'now'
shutdown now|unexpected 'now'
click|Usage: click button
click 1|Usage: click button
click 1 2 3|unexpected '3'
drag 1 2|Usage: drag <x1>
move 1|Usage: move <x> <y>
move 1 2 3|unexpected '3'
move 99999 1|Usage: move <x> <y>
mousedown 1|Usage: mousedown
mouseup 1 2|unexpected '1 2'
dialog extra|unexpected 'extra'
debugger now|unexpected 'now'
COMMANDS

command_forms
breakpoint_commands
long_times
untypable
big_numbers
cut_short
doc_examples "$names"
summary
