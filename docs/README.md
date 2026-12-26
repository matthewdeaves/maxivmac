# Documentation index

The first two lists are for people who use maxivmac.  The last one records how
it was built: plans, designs and findings, which may describe work that was
never done or has changed since.

## Using maxivmac

- [Project README](../README.md): install, run, command line options
- [What this fork changes](FORK-CHANGES.md): everything that differs from upstream
- [Scripting](features/SCRIPTING.md): headless runs, script commands, exit statuses
- [Debugger](features/DEBUGGER.md): the `(dbg)` prompt, breakpoints, traces
- [DaynaPORT Ethernet](features/NETWORKING_DAYNAPORT.md): the network adapter and its backends
- [ethhub](features/ETHHUB.md): a virtual LAN between emulators
- [Finding address errors](features/SCRIPTING.md#address-errors---report-odd-access): `--report-odd-access`
- [Networking through SLIP](../README.md#slip-networking): MacTCP over the serial port
- [Shared Drive](features/SHAREDRIVE.md): a host folder as a Mac volume
- [Clipboard Sync](features/CLIPBOARD.md)
- [Tool Disk](features/TOOL_DISK.md)
- [User interface](features/UI.md)
- [imgutil](IMGUTIL.md): working with disk images
- [Diagnostic logging](LOG.md)
- [Known bugs](BUGS.md)

## Working on maxivmac

- [Building and running the tests](BUILDING.md)
- [Code style](STYLE.md) and [naming](NAMING.md)
- [Glossary](GLOSSARY.md)
- [Static analysis](STATIC_ANALYSIS.md)
- [Network tests: MacTCP ping](features/NETWORKING_TESTING.md) and the
  [containerised end-to-end test](features/NETWORKING_E2E.md)
- [Real Mac SE checklist](features/REAL_HARDWARE_SE.md)
- [CI/CD](features/CICD.md)
- [SLIP networking](features/NETWORKING.md): the plan it was built from

## Plans, designs and findings

Everything else in this folder and in [features/](features/),
[done/](done/), [roadmap/](roadmap/) and [specs/](specs/) is a plan, design,
audit or to-do list.  In particular files named `*_PLAN.md`, `*_DESIGN.md` and
`TODO*.md` are not user documentation.  [FINDINGS.md](FINDINGS.md) is the log of
problems found in this fork and what was done about them.
