#!/bin/bash
# MacTCP ping over the emulated DaynaPORT, end to end.
#
#   test/net/run-ping.sh [path/to/maxivmac]
#
# Prepares the test disk if needed (prep-disk.sh; cached in $MAXIVMAC_NET_CACHE),
# then, on a fresh copy of it, in ONE emulator session (the Network cdev's
# EtherTalk choice lives in PRAM, which is not kept between runs):
#   boot -> Chooser: AppleTalk Active -> Network cdev: EtherTalk -> drag MacTCP into
#   the System Folder -> Restart -> MacTCP cdev: Ethernet Built-In, manual
#   10.0.2.15/24, gateway 10.0.2.2 -> Restart -> MacTCP Ping 10.0.2.2
# Passes when the guest ran the whole script, the run saw five ICMP echo
# replies (SCSI trace) and the Ping window shows 5 packets out and 5 in.
#
# MODEL=MacSE runs the same flow on the Mac SE (ROM: MAXIVMAC_ROM_SE; about 5 min).
# MAXIVMAC_ARGS: extra emulator arguments (e.g. --eth-latency=0 for the control run).
#
# Exit: 0 pass, 1 fail, 77 skip (an input is missing; see lib.sh).
# Evidence (screenshots, scsi trace, log) goes to $MAXIVMAC_OUT_DIR.
set -uo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
[ $# -ge 1 ] && EMU="$1"
export MAXIVMAC="$EMU" # for prep-disk.sh
check_common
need_tool hls; need_tool hmount; need_tool humount
if [ ! -f "$NET_DISK" ]; then
    check_prep
    "$NETDIR/prep-disk.sh" "$NET_DISK" || exit $?
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-ping.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
OUTSUF=""; [ "$MODEL" = MacPlus ] || OUTSUF="-$MODEL"
export MAXIVMAC_OUT_DIR="${MAXIVMAC_OUT_DIR:-$CACHE/ping-out$OUTSUF}"
mkdir -p "$MAXIVMAC_OUT_DIR"

# The script is a list of `source` lines, one per block, so a failure message
# names the block's file and line (`source` runs the lines in place, waits
# included; the quotes are needed because of the slashes).  `log` marks each
# block in the output.
BLOCKS="boot chooser cpopen ether move restart cpopen mactcp-open mactcp-config mactcp-close restart launch ping"
: > "$WORK/ping.dbg"
for b in $BLOCKS; do
    # a model-specific block (scripts/ping/$MODEL/) replaces the common one
    f="$NETDIR/scripts/ping/$b.inc"
    [ -f "$NETDIR/scripts/ping/$MODEL/$b.inc" ] && f="$NETDIR/scripts/ping/$MODEL/$b.inc"
    printf 'log "block: %s"\nsource "%s"\n' "$b" "$f" >> "$WORK/ping.dbg"
done
cp "$WORK/ping.dbg" "$MAXIVMAC_OUT_DIR/ping.dbg"

# The SE needs real-time speed: AppleTalk calibrates a DBF loop against the
# Time Manager, and the speed-up (VIA timers frozen while the CPU runs on)
# makes the measured time 0 -> "divide by zero" (FINDINGS F41).
SPEED=""
if [ "$MODEL" != MacPlus ]; then
    case " ${MAXIVMAC_ARGS:-} " in *" --speed="*) ;; *) SPEED="--speed=0" ;; esac
fi

cp "$NET_DISK" "$WORK/disk.hfs"
# shellcheck disable=SC2086 # several options in one variable
"$EMU" --headless --silent --model="$MODEL" --rom="$ROM" \
    --scsi4=daynaport --eth=slirp --diag=scsi $SPEED ${MAXIVMAC_ARGS:-} \
    --dbg-script="$WORK/ping.dbg" "$WORK/disk.hfs" \
    > "$MAXIVMAC_OUT_DIR/ping.out" 2> "$MAXIVMAC_OUT_DIR/ping.err"
rc=$?
echo "emulator exit $rc"
[ "$rc" -eq 0 ] || { echo "FAIL  script did not complete (exit $rc); see $MAXIVMAC_OUT_DIR/ping.out"; exit 1; }

# Evidence 1: echo replies seen by the adapter.  An echo request is a 98-byte
# frame the guest writes; a reply is READ data of 6 + 98 + 4 = 108 bytes.
replies=$(grep -c 'DATA-IN len 108 ' "$MAXIVMAC_OUT_DIR/ping.out" || true)
requests=$(grep -c 'DATA-OUT record 98 bytes' "$MAXIVMAC_OUT_DIR/ping.out" || true)
echo "echo requests written: $requests, 108-byte READ records: $replies"
# Evidence 2: what the Ping application drew.
if grep -q '5/5/0/0' "$MAXIVMAC_OUT_DIR/ping.out"; then tally=yes; else tally=no; fi
echo "Ping window tally 5/5/0/0 drawn: $tally"
if [ "$replies" -ge 5 ] && [ "$requests" -ge 5 ] && [ "$tally" = yes ]; then
    echo "PASS  MacTCP ping 10.0.2.2: 5 sent, 5 received"
    exit 0
fi
echo "FAIL  (see screenshots in $MAXIVMAC_OUT_DIR)"
exit 1
