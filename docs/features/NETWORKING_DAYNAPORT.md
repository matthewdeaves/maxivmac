# DaynaPORT Ethernet (SCSI/Link)

maxivmac can present a DaynaPORT SCSI/Link Ethernet adapter on the SCSI bus.
Unlike the SLIP serial route ([NETWORKING.md](NETWORKING.md)) the guest sees a
real Ethernet link: EtherTalk, and MacTCP over Ethernet, with the stock Dayna
driver. The driver is Dayna's software and is **not included** with maxivmac:
you have to supply the "DaynaPORT Installer" yourself (the steps are in
[NETWORKING_TESTING.md](NETWORKING_TESTING.md)). It needs a Mac with SCSI (Plus, SE, Classic). The Mac II family is not
supported: `--scsiN` there is refused with an error, because /DACK pseudo-DMA
is not decoded on that path and a driver could not transfer data.

```sh
maxivmac --model=MacPlus --rom=MacPlus.ROM --scsi4=daynaport --eth=slirp disk.hfs
maxivmac --model=MacPlus --scsi4=daynaport \
         --eth=slirp,hostfwd=tcp::8080-10.0.2.15:80 --eth-mac=02:00:00:aa:bb:cc disk.hfs
```

## Two emulated Macs on one network

You need: a ROM and a System 6 disk (each Mac gets **its own copy** of the
disk), Dayna's "DaynaPORT Installer" as an HFS floppy image (not included,
[NETWORKING_TESTING.md](NETWORKING_TESTING.md#inputs-none-of-them-is-in-the-repository)),
and the hub:

```sh
cmake --build bld/linux --target ethhub
cp system.hfs mac1.hfs && cp system.hfs mac2.hfs
bld/linux/ethhub --listen 127.0.0.1:5555 &

# one terminal for each Mac
maxivmac --model=MacSE --rom=MacSE.ROM --speed=0 --scsi4=daynaport --eth=hub:127.0.0.1:5555 mac1.hfs installer.hfs
maxivmac --model=MacSE --rom=MacSE.ROM --speed=0 --scsi4=daynaport --eth=hub:127.0.0.1:5555 mac2.hfs installer.hfs
```

Then, inside **each** Mac:

1. **Driver.** Open the installer floppy, start *Installer*, *Custom Install*,
   tick "AppleTalk" and "DaynaPORT SCSI/Link", install and restart. This is
   needed once per disk.
2. **EtherTalk.** In the Chooser set AppleTalk **Active**; in Control Panel >
   Network choose **EtherTalk**.
3. **MacTCP, only if you need TCP/IP, and only after step 2.** With MacTCP
   already in the System Folder the switch to EtherTalk fails for lack of
   memory (FINDINGS F24). Keep it outside, switch, then drag it in and
   restart. A hub has no gateway and no DHCP: give each Mac its own manual
   address.

**Speed.** Keep `--speed=0` (the speed of a real Mac): on the SE, AppleTalk
start-up stops with "divide by zero" at anything faster (FINDINGS F41), and
network time-outs assume a real network's pace.

What is checked: one System 6 guest talking to a program on the hub
([NETWORKING_E2E.md](NETWORKING_E2E.md)), and frames between several emulator
network backends on a real `ethhub` (test `eth_hub_ethhub`). Two guests talking
to each other has no automated test.

## Options

| Option | Meaning |
|--------|---------|
| `--scsiN=daynaport[,multiframe]` / `none` | Attach (or not) a DaynaPORT at SCSI ID N, 0-6. Any ID works; the Mac is ID 7. `multiframe` packs several received frames into one READ (default: one frame per READ, like BlueSCSI; unverified against the real driver). |
| `--eth=slirp[,hostfwd=...]` | Backend. A key with no value or given twice (except `hostfwd`), and `hostfwd` with a hub, are refused. `slirp` is user-mode NAT, and **the guest can reach services on the host's loopback through it** (see [What a slirp guest can reach](#what-a-slirp-guest-can-reach)); `hub[:HOST[:PORT]]` joins an ethhub virtual LAN (below; default `127.0.0.1:5555`); `none` is a cable that is out. **Default:** `slirp` in an interactive run (when built with libslirp), `none` with `--headless` or `--dbg-script`. libslirp runs on the host clock and real sockets, so a live link would make scripted runs non-deterministic; give `--eth=slirp` explicitly to get one there (a note is printed when the default applies). |
| `hostfwd=tcp:[HOSTIP]:HOSTPORT-GUESTIP:GUESTPORT` | Port forward from the host into the guest, TCP or `udp`; `GUESTIP` may be empty (= 10.0.2.15). `HOSTIP` is the host address to listen on, a dotted quad; **empty means 127.0.0.1**, so the forward is reachable from this machine only. `0.0.0.0` (or an interface address) exposes it to the network and prints a warning. Repeatable. |
| `--eth-mac=xx:xx:xx:xx:xx:xx` | Adapter MAC. Default `02:6d:78:76:6d:01` (locally administered); with `--eth=hub:` the default is a random `02:6d:78:xx:xx:xx`, printed at start. A guest can override it with the driver's set-MAC command. |
| `--eth-latency=DURATION` | Minimum delay before a received frame is visible to the guest, measured on the **emulated** clock. Default `10ms`; `500us`, `1s` (at most one second); `0` or `off` disables. A unit is required. See "Receive latency" below. |
| `--net-redir=tcp:[HOSTIP:]HOSTPORT:GUESTIP:GUESTPORT` | The same port forward as `hostfwd=`, as an option of its own, so that it also works with `--serial-a=slip`. Loopback only unless `HOSTIP` is given. The old spelling `--slip-redir` still works and, as in upstream, listens on every interface. |
| `--diag=scsi` | Trace every CDB, data record and status the target sees. |

The same settings exist as `.mac` file keys: `scsi0` ... `scsi6`, `eth`,
`eth-mac`, `eth-latency`, and (repeatable) `net-redir`.

slirp addressing (one `SlirpStack::Config` in the code): network 10.0.2.0/24,
gateway 10.0.2.2, DNS 10.0.2.3, guest 10.0.2.15. Configure MacTCP manually with
those, or use the gateway as router; there is no DHCP-driven setup in System 6
MacTCP.

## What a slirp guest can reach

slirp is NAT, not a firewall.  The guest can open connections to any machine the
host can reach, **including services that listen only on the host's own
loopback address**: the guest's 10.0.2.2 is the host's 127.0.0.1.  Development
servers, databases and other services that trust local connections are exposed
to whatever runs in the emulated Mac.  Run untrusted guest software with
`--eth=none`, or on a host (or container) that has nothing on loopback.  Port
forwards go the other way, from the host into the guest, and listen on
127.0.0.1 unless you give a host address.

## Joining an ethhub: `--eth=hub:HOST:PORT`

`EthHub` (`src/devices/eth_hub.{h,cpp}`) speaks the wire format of
`tools/ethhub` (`ETHHUB.md`): one raw Ethernet frame (14..1514 bytes) per UDP
datagram, a zero-length datagram as hello/keepalive. Start a hub, then point
each emulator at it:

```sh
bld/linux/ethhub --listen 127.0.0.1:5555 &      # cmake --build bld/linux --target ethhub
maxivmac --model=MacPlus --scsi4=daynaport --eth=hub:127.0.0.1:5555 disk1.hfs
maxivmac --model=MacPlus --scsi4=daynaport --eth=hub:127.0.0.1:5555 disk2.hfs     # another instance, same LAN
```

- The socket is non-blocking; the emulation thread never waits. A frame is
  dropped (and counted) when the socket would block. `HOST` (IPv4 address or
  name) is resolved once, at start, so a name lookup can delay start-up but
  nothing later. IPv6 literals are not supported (the hub is IPv4 only).
- A hello goes out at start and then every 5 s of **wall** time (the hub drops
  a client after 60 s of silence), however fast or slow the emulation runs, and while it is paused (a timer
  thread sends them, not the emulation tick).
- **Key.** `--eth=hub:HOST:PORT,key=FILE` (or `MAXIVMAC_HUB_KEY_FILE=FILE`)
  makes the hello the 13-byte keyed hello that a hub started with
  `--key-file` requires (`ETHHUB.md`, Authentication; `eth_hub_auth.h`). FILE
  must be mode 0600, 16..1024 bytes; a bad file means "no network" with a
  message, never a silent plain hello. Without a key the wire is unchanged. A
  keyed emulator against a hub without a key does not join (the hub drops the
  hello as a short datagram); the clocks of the two hosts must agree to within
  the hub's `--auth-window` (60 s).
- Received frames go through the usual 64-frame drop-oldest queue. Datagrams
  from any source other than the hub, and datagrams of 1..13 or more than 1514
  bytes, are ignored and counted. Counters are printed to stderr when the
  emulator exits if anything was dropped.
- **Link state is not hub liveness.** UDP has no connection, so the link is
  "up" as soon as the socket exists, hub or no hub. With no hub listening the
  guest sees a link that carries nothing.
- **MACs.** Two emulators with the same MAC on one hub would silently steal
  each other's traffic (the hub learns MAC -> client). With a hub and no
  `--eth-mac`, the adapter therefore gets a random locally administered MAC
  `02:6d:78:xx:xx:xx` (24 random bits, negligible collision odds for a handful
  of emulators) and prints it. Pass `--eth-mac` for a fixed, repeatable MAC
  (needed for repeatable scripted runs). The guest can still override it with
  the driver's set-MAC command; that is the guest's responsibility.
- Tests: `test/test_eth_hub.cpp` (loopback fake hub, fake wall clock, the
  RFC 4231 HMAC vectors, key files) and the
  ctest `eth_hub_ethhub`, which (plain, then with a key) starts the real `ethhub` and runs three
  `EthHub` backends through broadcast, unicast and unknown-unicast flooding
  (`test/eth_hub_it.cpp`; needs `MAXIVMAC_ETHHUB`).
- `--eth-latency` applies to hub frames too (default 10 ms of emulated time).
  Frames are collected once per emulated tick, so a hub frame reaches the
  guest up to one tick (1/60 s) after it arrives at the socket.

## Receive latency

libslirp answers an ICMP echo or an ARP request inside `send()`, so the reply
was already queued before the guest's WRITE had returned, and the very next
READ (2 to 4 ms of emulated time later) delivered it. MacTCP Ping loses a reply that arrives that early: echo #2
and later were logged as timeouts although every reply reached the guest
(observed with System 6.0.8, MacTCP 2.0.6, MacTCP Ping 2.0.2; the first echo
survives only because it goes out from MacTCP's deferred queue after the ARP
exchange). A real LAN never answers within microseconds either.

`EthLatency` (`src/devices/eth_latency.h`) is a decorator around any
`EthernetBackend`. It time-stamps each received frame when it first sees it
(right after every `send()`, and in `poll()`) and shows it to the target only
`--eth-latency` later. The clock is the emulator's cycle counter
(`g_ict.getCurrent()`), so the delay is emulated CPU time (script time,
[SCRIPTING.md](SCRIPTING.md#script-time-and-guest-time)): deterministic for a given
emulated run, independent of `--speed`, of the host clock and of how often the
driver polls. Frame order is kept and the held queue is bounded like every
backend's queue (64 frames, drop-oldest, counted in the lost-frames statistic).
Backends stay simple (they know nothing about it); the factory
(`CreateScsiTarget`) adds the decorator when a clock is supplied and the
latency is not zero. Unit tests: `test/test_eth_latency.cpp` (fake clock,
`FakeEthernet`, and a DaynaPORT READ after a WRITE).

**How the default was chosen.** The first guess, 2 ms, did not help: the
guest's next READ already comes 2.2 to 4.2 ms after the WRITE (measured on the
emulated clock), so a 2 ms hold changed nothing. With the full MacTCP flow of
`test/net/run-ping.sh` (5 echoes to 10.0.2.2, scored 5 out / 5 in):

| `--eth-latency` | 0 / 2 ms | 4 ms | 6 ms | 8 ms | 10 ms | 14 ms | 20 ms | 100 ms | 300 ms |
|---|---|---|---|---|---|---|---|---|---|
| result | 1 of 5 | fail (6 requests) | 5/5 | 5/5 | 5/5 | 5/5 | 5/5 | 5/5 | 5/5 |

The reply has to arrive more than about 4 ms after the send; 10 ms leaves a
margin and is still far below any timeout MacTCP uses. Why MacTCP Ping needs
that long was not investigated in the guest.

A latency also adds to real round-trip times (a ping through slirp shows
about 10 ms more than the host path), which is harmless for the 1 s resolution
of the classic TCP/IP tools.

## Limits

- No tap/bridge backend (the factory leaves room for it).
- Only unicast/broadcast/exact-match multicast filtering; no hash filter, no
  promiscuous mode.
- Receive mode bits of `0x0C` other than the MAC override are accepted and ignored.
- The multi-frame flag value (0x10 in the last flag byte) follows the
  BlueSCSI/PiSCSI protocol notes and has not been checked against the Dayna
  driver with more than one frame pending; hence packing is opt-in.
- Two DaynaPORTs in one Mac (`--scsi3=daynaport --scsi4=daynaport`) each get
  their own slirp instance with the same addressing, MAC and port forwards
  (`--eth` is for the whole machine). With a `hostfwd` the second cannot bind
  and the emulator ends with status 3. Use one adapter.

## For maintainers

### Architecture

```
guest driver --SCSI--> Ncr5380 --ScsiTarget--> DaynaPortTarget --EthernetBackend--> EthSlirp --> SlirpStack --> libslirp
                                                    |                              EthNull ("none")
                                                    +-- MAC, multicast list, statistics
```

`EthernetBackend` (`src/devices/eth_backend.h`) is the seam: `linkUp`,
`send` (14..1514 bytes, no FCS), `peekSize`/`receive` (peek before dequeue),
`poll` (once per emulated tick, non-blocking) and a drop counter. Backends run
on the emulation thread and never block; start-up may be asynchronous
(`linkUp` false then true). Each backend owns a 64-frame receive queue that
drops the oldest frame on overflow (`FrameQueue`). `CreateEthBackend()`
(`eth_factory.cpp`) is table driven, so another backend (a hub, a tap) is one
table entry. Tests use `FakeEthernet` (`test/eth_fake.h`) only.

`DaynaPortTarget` owns the adapter state: MAC, multicast list, receive filter,
statistics, enable flag. Presence means "attached"; there is no probe through
the backend.

### What the target does differently from the donor

The command set comes from the Mini vMac DaynaPORT fork by Mikhail Kandel
(GPL-2.0-only), whose protocol references are BlueSCSI-v2 and the PiSCSI Dayna Port notes
(protocol facts only; no code from either is copied here).
Fixes, each with a test in `test/test_daynaport.cpp`:

1. READ peeks the next frame's size before dequeueing. A frame that cannot
   fit the READ's allocation length is **dropped** (counted in `rxOversize`)
   and the READ returns the empty six-byte header. Leaving it queued behind
   CHECK CONDITION would wedge receive: the real driver never sends REQUEST
   SENSE and retries with the same length.
2. A record is `[size:2][flags:4][frame+FCS:n+4]`; flag byte 5 = 0x10 on a
   record when another frame is still queued. With the `multiframe` option
   READ packs several records while they fit (the frame after the last one
   that fits stays queued); by default it returns one. A lone frame is
   byte-identical to the donor's layout. The 0x10 value is unverified
   (PiSCSI's `e_more_data_available` may be 0x00000001).
3. Link down is not a SCSI error: TEST UNIT READY succeeds, READ returns an
   empty record, WRITE is dropped silently.
4. Works at any SCSI ID.
5. Statistics are real: GET MAC returns the MAC plus three big-endian
   counters (alignment errors, CRC errors, frames lost = backend queue drops).
   rx/tx/tx-dropped/filtered/oversize counts are kept in the target
   (saturating). Frames are dequeued when a READ is built, so a READ cut short
   by a bus reset or ABORT loses them; they are counted in `rxLost`.
6. MAC override (`0x0C` with flag `0x40`) is accepted; `0x0D` replaces the
   multicast list; receive filtering passes our MAC, broadcast and listed
   multicast only.
7. Bus reset and BUS DEVICE RESET restore the power-on state (disabled,
   default MAC, empty multicast list, queue and sense cleared, including frames
   still held back by `--eth-latency`; ENABLE and disable discard them too).
   ABORT does not.
   Sense data lasts until the next command other than INQUIRY and REQUEST SENSE.

The NCR5380 bus gained `ScsiTarget::cdbLength()` so the Dayna vendor opcode
`0x80` is a 6-byte CDB rather than the group-4 length of 16.

### What the real driver does

Observed with the System 6.0.8 image with the original Dayna SCSI/Link driver
(Network control panel, "EtherTalk Alternative"), `--scsi4=daynaport --diag=scsi`:

```
reset                                       (SCSI bus reset by the SCSI Manager, twice at boot)
08 00 00 00 01 00   READ, 1 byte   -> CHECK CONDITION   (boot-time probe, twice; no INQUIRY at boot)
-- user chooses EtherTalk in the Network cdev --
12 00 00 00 25 00   INQUIRY 37     -> "Dayna   SCSI/Link       2.0f"
0E 00 00 00 00 80   ENABLE
09 00 00 00 12 00   GET MAC (18 bytes)
0D 00 00 00 06 00   SET MULTICAST, 6 bytes = 09:00:07:FF:FF:FF (AppleTalk)
09 00 00 00 12 00   GET MAC
0A 00 00 00 32 80   WRITE, framed: 4-byte header (00 32 00 00), 50-byte frame, 4-byte zero header
08 00 00 05 F4 C0   READ 1524, polled ~every 10 ms between WRITEs; empty record (6 bytes)
```

The 50-byte frames are AppleTalk AARP probes (802.3/SNAP, `AA AA 03 00 00 00 80 F3`)
to `09:00:07:FF:FF:FF`, followed by 42- and 69-byte frames (NBP). The switch to
EtherTalk completes without error, with `--eth=slirp` and with `--eth=none`.
The driver never issued REQUEST SENSE, MODE SENSE or the vendor 0x80 command in
this session, which did not exercise receiving a real frame, multi-frame READ or
MacTCP (for MacTCP see [NETWORKING_TESTING.md](NETWORKING_TESTING.md)).

### Timing and the wall clock

REQ is asserted with zero latency; nothing is paced by the wall clock, and the
driver worked without delays. libslirp, however, runs on the host's steady
clock (TCP retransmit and ARP timers) while `poll()` runs once per emulated
tick. At high `--speed` the guest runs many times faster than real time, so
network round trips look very slow to it, MacTCP may time out and
retransmit in bursts ("retransmit storms"), and a stalled host leaves the guest
believing the network is gone. On the Mac SE, AppleTalk start-up needs `--speed=0` (real-time) or it bombs with
"divide by zero" (FINDINGS F41). The MacTCP ping of
[NETWORKING_TESTING.md](NETWORKING_TESTING.md) passes on the Plus at maximum
speed; a TCP connection at high speed has not been measured, so use 1x if one
stalls or repeats itself. libslirp's timers are fired from `poll()` (their
expiry is in milliseconds on the clock `clock_get_ns()` reports in nanoseconds).
