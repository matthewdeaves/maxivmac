# What this fork changes (for upstream users)

Everything below is additive or a deliberate, listed behaviour change. Golden
files still verify, and `--slip-redir` means what it did.  A command line or `.mac` file that said something twice, or asked for
what cannot be done, was carried on with before and is now refused (the table
below).

## New (one command each)

`disk.hfs` is your own System disk and `MacPlus.ROM` or `MacSE.ROM` your own
ROM, in the current directory or `data/roms/`, or named with `--rom=`.

| Feature | Try it |
|---|---|
| DaynaPORT SCSI Ethernet on any SCSI ID | `maxivmac --model=MacPlus --scsi4=daynaport --eth=slirp disk.hfs` |
| Shared virtual LAN (UDP hub) | `cmake --build bld/linux --target ethhub && bld/linux/ethhub &` then `maxivmac --model=MacPlus --scsi4=daynaport --eth=hub disk.hfs` |
| Port forward, host to guest | `maxivmac --model=MacPlus --scsi4=daynaport --eth=slirp --net-redir=tcp:8080:10.0.2.15:80 disk.hfs` |
| Eth latency model | `maxivmac --model=MacPlus --scsi4=daynaport --eth-latency=2ms disk.hfs` |
| Headless scripts that report failure in the exit status | `maxivmac --headless --model=MacPlus --dbg-script=test/scripts/boot_wait.dbg disk.hfs` |
| Leave the disk images untouched (`--disk-snapshot`) | `maxivmac --model=MacPlus --disk-snapshot disk.hfs` |
| Find address errors that only real 68000s show | `maxivmac --model=MacSE --report-odd-access disk.hfs` |
| Startup disks survive a guest Restart | `maxivmac --model=MacSE disk.hfs` then Special > Restart |

New script commands (see [SCRIPTING.md](features/SCRIPTING.md)): `expect`,
`if`, `on`, `drag`, `move`, `mousedown`, `mouseup`, `clear text`,
`log "message"`; `info keys` and `info text`; `wait text ... recent`;
`key ... hold` and `click ... hold`; `drive` can be written `dr`.

New options also have `.mac` file keys: `scsi0` to `scsi6`, `eth`, `eth-mac`,
`eth-latency`, `net-redir`.  Options that take a value accept `--opt=value` and
`--opt value`.  `--diag=scsi` traces the SCSI bus and its targets.

## Behaviour changes

### Exit statuses and errors

A script run now says why it failed ([table](features/SCRIPTING.md#exit-status)):
0 all done, 1 script failure, 2 bad options or a bad script, 3 start-up
failure, 4 a `wait` timed out.  Upstream used 1 for timeouts and `fail`, and
often carried on and exited 0 after an error.

| Area | Now | Was |
|---|---|---|
| `wait` timeout | exit 4 (`expect` exits 1) | exit 1 |
| unknown option or bad value for one (an empty value, `--ram=banana`) | exit 2 | exit 1, or ignored |
| an option or `.mac` key given twice; a surplus or empty argument to a script command; `exit` outside 0 to 255 | exit 2 | the last one won, or the rest was ignored |
| something asked for that cannot take effect (`--eth*` without an adapter, `--report-odd-access` on a 68020, `--verify` with `--speed`) | exit 2 | silently ignored |
| options given beside a `.mac` file | merged; the command line wins (`--model` is refused) | dropped |
| `--trace` with `--trace-cpu` | exit 2 | only `--trace` was written |
| `--trace`, `--trace-cpu`, `--record` or `--verify` beside a `.mac` file, or with a model picked in the selector | done as asked | nothing happened |
| `--speed=max` (255) | the same as 5 (32x); ticks end, so timeouts come | the first tick never ended |
| `--record` with `--speed=N` | the file names that speed | it named 4 |
| `launch` | the script waits until the program is running (up to 20 s of guest time, or the time given); if it does not start, `LAUNCH FAILED` and exit 1 | returned at once and the script carried on |
| `--ram` or `.mac` `ram=` of a size the model does not boot with | refused, naming the sizes; exit 2 | accepted; the guest saw less memory, or did not start |
| `--model` or `--romdir` beside a `.mac` file; `hostfwd=` with a hub; a `--eth` key with no value | exit 2 | ignored |
| a fault inside a `.mac` file (unknown key or model, bad value) | exit 2 (a file that cannot be opened: 3) | exit 1, or ignored |
| an unknown `--model`, `--diag` name, `--eth` kind or `--serial-a` mode, or a backend this build lacks; a bad hub address, MAC or latency | exit 2 with the valid names, windowed runs too | a windowed run carried on with another model or no network |
| `click button` with no dialog or no such button | exit 1 | carried on |
| bad or unknown script command (including `build-init.sh` scripts in the GUI build) | names file, line and text; exit 2 | reported and the script carried on |
| script asks for what is not there (a `source` file, a symbol, a setting, a reference picture, an untypable character, a failed screenshot or `drive mount`) | ends the run with 2 or 1; an interactive prompt only reports it | carried on |
| script that stops early (guest shut down with script left, or `launch`/`shutdown` not followed by a `wait`) | exit 1 | exit 0 |
| an empty text pattern (`if`, `on`, `break text`, `click button`); port 0 in a forward | exit 2 | matched anything; accepted |
| `commands` block in an unattended script | rejected, exit 2 | the lines after it ran at once |
| missing or unusable ROM | named, exit 3; a ROM named with `--rom` has no fallback | silent, exit 0 |
| disk, shared folder or network that was asked for and cannot be attached | exit 3 (a missing disk or folder only in unattended runs) | warning or nothing |
| `--headless` without `--model=` or a `.mac` file | exit 2 | crash (F26) |

### Scripts and debugger

| Area | Now | Was |
|---|---|---|
| time suffixes `s`, `ms`, `t` | emulated CPU time; the guest sees 1/2^speed of it (1/16 by default); `t` counts guest ticks ([more](features/SCRIPTING.md#script-time-and-guest-time)) | 8,000,000 scheduler units per "second", about 16 ms on a Plus. Raw numbers, `k` and `M` are unchanged |
| `wait` default timeout | 60 s of guest time, whatever `--speed` (`set default-timeout`, which now works; `timeout` is an old spelling) | 40,000,000 units (about 80 ms) |
| `clear` | a command (`clear text`), so it no longer abbreviates `clearkeys`; likewise `ex` is now ambiguous (`exittoshell`, `expect`) | abbreviations of `clearkeys` and `exittoshell` |
| script `key` | down for two of the guest's 60 Hz ticks (whatever `--speed`); `key ... hold <duration>` for longer | a very short press (about 0.16 ms), too brief for programs that poll the keyboard |
| `find` | pairs of hex digits (an odd count without `$` or `0x` is refused) and `"quoted text"` | |
| `disas <start> +<len>`; `set *<addr>.b/.w/.l` | work | `+<len>` and the `.b` suffix were not understood |
| `--trace=` or `--trace-cpu=` that cannot be written | exit 3 | wrote to stderr |
| `step`, `stepi`, `next`, `finish`, `until` in a script | the script goes on with the next line when done | the run dropped to the prompt |
| a bare number after `wait screen "ref.png"` | the match percentage | a timeout in units |
| `source` inside a script | runs in place, then the script goes on; several `--dbg-script` files run in order | the lines after `source` were lost |
| `wait text` | matches the drawn string itself, including bare Pascal strings | matched the trace formatting of it |
| script lines | `# ...` after a command is a comment; inside quotes `\"` and `\\` stand for `"` and `\`; an unclosed quote or a stray character is refused | `#` and unknown characters were dropped or misread; no escapes |
| numbers | `$`, `0x` or a literal that does not fit 64 bits is an error | taken as some other value |
| a time of 0 (`off`, `none`) | refused by `wait for`, `hold` and `recent`; still "no timeout" for a timeout | accepted; `wait for 0` as a first line never ended |
| screenshots | relative paths go under `MAXIVMAC_OUT_DIR` if set; directories are made and the full path is printed | current directory |
| `data/` files | also found through `MAXIVMAC_ROOT`, next to the executable or in the source tree | current directory only |
| guest log format | width and precision limited to 3 digits each | unbounded |
| odd-address report | names application, segment and procedure when known | new in this fork |

### Machine, options and devices

| Area | Now | Was |
|---|---|---|
| `--speed` / `--scale` | whole number in range (speed 0..5 or `1x`..`32x`, 255 or `max`; scale 1..16), else exit 2 | `atoi`, anything went through |
| CPU: X flag after `ASR`/`ASL` | correct when an instruction reads it later | could be wrong |
| Restart | re-inserts the startup disks | disks were gone |
| SCSI | a real NCR5380 bus model with targets on any ID | a stub |
| debug socket | mode 0700 (umask 0077 around bind); SIGPIPE ignored | default umask |
| SLIP decoder | an unterminated frame is capped at 64 KiB, then resynchronises | unbounded |
| extfs | one guest read/write capped at 64 MiB | unbounded |
| `--net-redir` / `--eth=slirp` forwards | loopback unless a host IP is given; a forward that cannot be opened stops start-up | new in this fork |
| `--slip-redir` (old spelling of `--net-redir`) | all interfaces, as upstream (a warning is printed) | same |
| DaynaPORT reset or ENABLE | also drops frames still held by `--eth-latency` | new in this fork |

Also fixed, with no change in normal use: bounds checks in the AppleDouble and
resource fork parsers and the icon tool; a build no longer needs `xxd`.

## New optional build dependencies

- libslirp >= 4.9: networking only; without it networking is compiled out.
- a sanitizer runtime (ASan/UBSan): only the hub's tests (`ethhub-tests`);
  the default build no longer needs it.

`ctest -LE net` skips the slow end-to-end ping tests (label `net`).

## Experimental and known limits

- `daynaport,multiframe` is unverified against real software.
- `--eth-latency` is tuned on MacTCP Ping only.
- ethhub authentication is a shared-secret join ticket (`--key-file`, off by default): no encryption, no per-datagram
  integrity, hellos replayable for 60 s. Rate limits are per client and generous. Keep it on loopback or a trusted LAN
  (FINDINGS F46).
- The Mac SE needs `--speed=0` for AppleTalk start-up (FINDINGS F41).
- A slirp guest can reach the host's loopback ([what that means](features/NETWORKING_DAYNAPORT.md#what-a-slirp-guest-can-reach), FINDINGS F38).
- Windows builds are not verified by the author.

## How it was verified

`ctest` (unit tests, the hub's tests under ASan, and
`test/run_script_tests.sh`; suites it cannot build show as disabled),
`test/verify.sh` (the 6 golden files, unchanged),
and end-to-end MacTCP ping on a Plus and an SE (`docs/features/NETWORKING_TESTING.md`).
The containerised end-to-end ladder (`docs/features/NETWORKING_E2E.md`, rungs R1-R6: ping, PeerTalk discovery and TCP, byte-order case, BomberTalk lobby, a short game and the end of a round) also passes.
The Windows build is cross-compile checked with `tools/windows-precheck.sh` (mingw-w64, gcc and clang); execution on Windows is covered only by CI.
