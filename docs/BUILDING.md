# Building maxivmac

## Source Layout

```
src/core/        — Core emulation (machine config, main loop, extensions)
src/cpu/         — 68000/68020 CPU emulator and instruction decode tables
src/devices/     — Hardware device emulation (VIA, SCC, IWM, SCSI, ADB, etc.)
src/debugger/    — Interactive debugger, scripting, breakpoints
src/guest/       — Guest memory introspection (dialog detection, etc.)
src/storage/     — Host file system, AppleDouble, drive manager
src/lang/        — Type registry and global registry
src/platform/    — Platform backend (ImGui + SDL3 for windowing/audio)
  common/        — Shared platform code: event queue, keyboard map, disk I/O
src/config/      — Build configuration headers and Mac file format
src/util/        — Utilities (MacRoman encoding, etc.)
src/resources/   — Application icon resources
```

## Quick Start (macOS)

The convenience script builds everything in one step:

```bash
./build-macos.sh
```

This is equivalent to:

```bash
cmake --preset macos
cmake --build --preset macos
```

The binary is at `bld/macos/maxivmac`. To clean, remove the `bld/` directory.

## Running the tests

```bash
cmake --preset linux            # or macos
cmake --build --preset linux
ctest --test-dir bld/linux --output-on-failure
```

This runs the unit tests, the ethhub tests and the scripting tests
(`test/run_script_tests.sh`, which needs the ROMs in `data/roms` and
`extras/disks/608.hfs`).  CTest ends with "The following tests did not
run", naming what was left out: the slirp suite without libslirp 4.9 or
later, the network tests without their inputs.

## Running

The emulator requires a ROM file and at least one disk image:

```bash
# Mac II
./bld/macos/maxivmac --model=MacII --rom=MacII.ROM disk.hfs

# Mac Plus
./bld/macos/maxivmac --model=MacPlus disk.img
```

Without `--rom`, `<MODEL>.ROM` (e.g. `MacSE.ROM`) is looked for in the current
directory, then in `--romdir`, then in `data/roms/` (under the current directory,
`$MAXIVMAC_ROOT` or beside the program, as for the data files below), then in
`roms/`.  A file named with `--rom` is that file or nothing.

### Data files

Definition files under `data/` (`data/debug/traps.def`, `types.def`,
`globals.def`, `errors.def`, `typemap.def`, `data/roms/`) are found
relative to the current directory first, then via `$MAXIVMAC_ROOT`, the
executable's location (`<exe>/../..`), and finally the source tree the
binary was built from.  Scripted runs can therefore start from any
directory.  If `traps.def` cannot be found the emulator prints a warning
(without it trap names and `wait text` do not work).

### Command-Line Options

| Flag | Description |
|------|-------------|
| `--model=MODEL` | Mac model: `MacPlus`, `MacSE`, `MacII`, `MacIIx`, `Classic`, `PB100`, `SEFDHD`, `Mac128K`, `Mac512Ke`, `MacPlusKanji`, `Twig43`, `Twiggy` (without it a window opens the launcher; `--headless` needs it or a `.mac` file) |
| `--rom=PATH` | Path to ROM file (auto-detected from model if omitted) |
| `--romdir=DIR` | Directory to search for ROM files |
| `--ram=SIZE` | a size the model boots with; `--help` lists them per model (default: the model's own) |
| `--screen=WxHxD` | Screen geometry: `512x342x1`, `640x480x8`, etc. (D = bits per pixel: 1, 2, 4, 8, 16 or 32) |
| `--speed=N` | Emulation speed: `0`=1x to `5`=32x (also written `1x`, `2x`, `4x`, `8x`, `16x`, `32x`), or `max` (the same as `5`); default `4` (16x) |
| `--scale=N` | Window scale factor (default: 2) |
| `--fullscreen` | Start in fullscreen mode |
| `--headless` | Run without GUI (for testing/automation) |
| `--disk-snapshot` | Never write to disk images: the guest works on a temporary copy of each |
| `--silent` | Disable audio output |
| `--shared=PATH` | Mount host directory as shared drive (repeatable) |
| `--serial-a=MODE` | Modem port backend: `loopback`, `file:tx=PATH[,rx=PATH]`, `pty`, `slip` (see the warning under this table) |
| `--serial-b=MODE` | Printer port backend (same modes as `--serial-a`) |
| `--net-redir=SPEC` | Port forward for slirp: `tcp\|udp:[hostip:]hostport:guestip:guestport`; listens on 127.0.0.1 unless `hostip` is given (`0.0.0.0` = every interface). `--slip-redir` is an alias that, as in upstream, listens on all interfaces |
| `--scsiN=TYPE` | SCSI target at ID N (0-6): `daynaport[,multiframe]`, `none` (not on the Mac II family) |
| `--eth=SPEC` | DaynaPORT Ethernet backend: `none`, `slirp[,hostfwd=FWD]` or `hub[:HOST[:PORT]][,key=FILE]` (ethhub LAN; default `127.0.0.1:5555`; FILE = the hub's shared secret). `FWD` is QEMU's spelling of `--net-redir`, `tcp\|udp:[HOSTIP]:HOSTPORT-[GUESTIP]:GUESTPORT`, e.g. `tcp::2323-:23`. Default `slirp`; `none` with `--headless`/`--dbg-script` (give `--eth=slirp` for a live link there). Forwards listen on 127.0.0.1 unless HOSTIP is given |
| `--eth-mac=MAC` | DaynaPORT MAC address (random on a hub unless given) |
| `--eth-latency=D` | Minimum delay of received frames on the emulated clock (default `10ms`, `0` = off) |
| `--debugger` | Start with debugger prompt (paused at first instruction) |
| `--dbg-script=FILE` | Execute `.dbg` script at debugger startup (repeatable) |
| `--debugserver[=PATH]` | Start debug server on Unix socket |
| `--trace-traps` | Enable A-line trap tracing to stderr |
| `--report-odd-access` | On 68000 models, report word and long accesses at odd addresses to stderr. Real hardware stops with system error 2 there; the emulator carries on. One line per place in the guest. The Mac SE ROM itself makes one at start-up |
| `--diag=LIST` | Enable diagnostic traces (comma-separated: `extfs`, `guest`, `sd`, …) |
| `--record=PATH` | Record golden file for non-regression testing |
| `--verify=PATH` | Verify against golden file (exit 0=pass, 1=fail) |
| `--trace=PATH` | Write CPU+IO text trace to file |
| `--trace-cpu=PATH` | Write CPU-only text trace to file |
| `--title=TEXT` | Window title |
| `-h`, `--help` | Show help |
| positional args | Disk image paths |

**Warning.** A guest on slirp (`--eth=slirp`, or SLIP through `--serial-a=slip`)
can reach services that listen on this host's loopback, and traffic on an ethhub
LAN is not encrypted.  Use them with software and networks you trust.

## Requirements

- **CMake** ≥ 3.20
- **Ninja** (recommended) or Make
- **SDL3** development libraries
- **OpenGL** (provided by the OS on macOS/Windows; Mesa on Linux)
- **macOS:** Xcode command-line tools (provides Clang)
- **Linux:** X11 development libraries (optional, for X11 support via SDL)
- **Windows:** MinGW or MSVC

Optional:
- **libslirp 4.9 or newer** — user-mode TCP/IP for `--eth=slirp` (with `hostfwd=` / `--net-redir`) and `--serial-a=slip` (auto-detected at configure time; Debian 13's 4.8 is too old, and the build then has no slirp)

## Build Presets

| Preset | Platform | Type | Notes |
|--------|----------|------|-------|
| `macos` | macOS | Release | Default macOS build |
| `macos-coverage` | macOS | Debug | Clang source-based code coverage |
| `macos-asan` | macOS | Debug | AddressSanitizer + UndefinedBehaviorSanitizer |
| `linux` | Linux | Release | Default Linux build |
| `windows` | Windows | Release | MinGW/MSYS2 |

```bash
cmake --preset <preset>
cmake --build --preset <preset>
```

## Manual Configuration

```bash
cmake -B bld -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build bld
```

## CMake Options

| Option | Default | Description |
|--------|---------|-------------|
| `MINIVMAC_ABNORMAL_REPORTS` | `0` | Enable abnormal-condition reports |
| `MINIVMAC_LOCALTALK` | `0` | Enable LocalTalk emulation |
| `MAXIVMAC_COVERAGE` | `OFF` | Clang source-based coverage instrumentation (use `macos-coverage` preset) |
| `MAXIVMAC_SANITIZE` | `OFF` | AddressSanitizer + UBSan (`macos-asan` preset, or `--preset linux -DMAXIVMAC_SANITIZE=ON`) |

## Static analysis

`tools/static-analysis.sh` (clang-tidy, cppcheck, shellcheck against a
ratcheted baseline); see [STATIC_ANALYSIS.md](STATIC_ANALYSIS.md).

## Building the INIT (macOS guest code)

`build-init.sh` compiles the classic Mac INIT that runs inside the emulated guest OS. It stamps the current git version into `macsrc/init/version.h`, then launches the emulator to drive THINK C 5.0 via a `.dbg` automation script.

**Prerequisites:**
- A working emulator build at `bld/macos/maxivmac`
- `macsrc/build.mac` — a `.mac` bundle containing the THINK C 5.0 environment and the INIT project

```bash
./build-init.sh
```
