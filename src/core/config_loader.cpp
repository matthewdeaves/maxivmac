/*
	config_loader.cpp

	Command-line argument parsing and MachineConfig construction.
*/

#include "core/config_loader.h"
#include "core/exit_status.h"
#include "devices/eth_spec.h"
#include <array>
#include "core/model_defs.h"
#include "core/diag.h"
#include "util/data_path.h"
#include "config/mac_file.h"
#include "devices/eth_spec.h"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <string>
#include <cstdlib>
#include <cstring>
#include <cctype>

static std::string toLower(const std::string &s)
{
	std::string result = s;
	std::transform(result.begin(), result.end(), result.begin(),
				   [](unsigned char c) { return std::tolower(c); });
	return result;
}

// Legacy aliases not covered by ModelDef slug or name fields.
static constexpr struct
{
	std::string_view alias;
	MacModel model;
} kLegacyAliases[] = {
	{"powerbook100", MacModel::PB100},
};

// Map a model name string to MacModel enum (case-insensitive).
bool ParseModelName(const std::string &name, MacModel &out)
{
	std::string lower = toLower(name);

	for (const auto &def : kModelDefs)
	{
		// Match against slug (case-insensitive)
		std::string defSlug(def.slug.size(), '\0');
		std::transform(def.slug.begin(), def.slug.end(), defSlug.begin(),
					   [](unsigned char c) { return std::tolower(c); });
		if (lower == defSlug)
		{
			out = def.id;
			return true;
		}

		// Match against canonical name (case-insensitive)
		std::string defName(def.name.size(), '\0');
		std::transform(def.name.begin(), def.name.end(), defName.begin(),
					   [](unsigned char c) { return std::tolower(c); });
		if (lower == defName)
		{
			out = def.id;
			return true;
		}
	}

	// Check legacy aliases
	for (const auto &[alias, model] : kLegacyAliases)
	{
		if (lower == alias)
		{
			out = model;
			return true;
		}
	}

	return false;
}

// Parse RAM size string like "1M", "2M", "4M", "8M" or just a number in bytes
static uint32_t parseRAMSize(const char *s)
{
	char *end = nullptr;
	unsigned long val = strtoul(s, &end, 10);
	if (end && (*end == 'M' || *end == 'm'))
	{
		return (uint32_t)(val * 1024 * 1024);
	}
	else if (end && (*end == 'K' || *end == 'k'))
	{
		return (uint32_t)(val * 1024);
	}
	// If just a number and it's small, assume MB
	if (val > 0 && val <= 128)
	{
		return (uint32_t)(val * 1024 * 1024);
	}
	return (uint32_t)val;
}

// Parse a whole-string integer in [lo, hi]; on a bad value warn and return `fallback`.
static int parseIntOption(const char *opt, const char *text, int lo, int hi, int fallback)
{
	char *end = nullptr;
	errno = 0;
	long v = strtol(text, &end, 10);
	if (end == text || *end != '\0' || errno == ERANGE || v < lo || v > hi)
	{
		fprintf(stderr, "Warning: %s must be %d..%d (got '%s'); ignored\n", opt, lo, hi, text);
		return fallback;
	}
	return static_cast<int>(v);
}

// --speed: 0..5 (1x..32x), or 255 / "max" for unthrottled (as upstream accepted).
static int parseSpeedOption(const char *text)
{
	if (strcmp(text, "max") == 0) return 255;
	char *end = nullptr;
	errno = 0;
	long v = strtol(text, &end, 10);
	if (end != text && *end == '\0' && errno != ERANGE && v == 255) return 255;
	return parseIntOption("--speed", text, 0, 5, -1);
}

// Parse screen spec "WxHxD" (e.g. "640x480x8")
static bool parseScreenSpec(const char *s, uint16_t &w, uint16_t &h, uint8_t &d)
{
	unsigned int tw, th, td;
	if (sscanf(s, "%ux%ux%u", &tw, &th, &td) == 3)
	{
		// Validate: depth must be a power of 2 in {1,2,4,8,16,32}
		if (td == 0 || (td & (td - 1)) != 0 || td > 32)
		{
			fprintf(stderr, "Invalid bit depth %u: must be 1, 2, 4, 8, 16, or 32\n", td);
			return false;
		}
		w = (uint16_t)tw;
		h = (uint16_t)th;
		// Convert bpp to log2: 1→0, 2→1, 4→2, 8→3, 16→4, 32→5
		uint8_t depth = 0;
		unsigned int bits = td;
		while (bits > 1)
		{
			bits >>= 1;
			depth++;
		}
		d = depth;
		return true;
	}
	if (sscanf(s, "%ux%u", &tw, &th) == 2)
	{
		w = (uint16_t)tw;
		h = (uint16_t)th;
		d = 0; // keep model default
		return true;
	}
	return false;
}

void PrintUsage(const char *progname)
{
	/* Build the diag module list from the single source of truth. */
	std::string diagList;
	for (size_t i = 0; i < DiagConfig::count(); ++i)
	{
		if (i) diagList += ',';
		const char *t = DiagConfig::tag(static_cast<DiagSubsystem>(i));
		for (const char *p = t; *p; ++p)
			diagList += static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
	}

	fprintf(stderr,
			"Usage: %s [options] [disk1.img] [disk2.img] ...\n"
			"\n"
			"Options:\n"
			"  --model=MODEL    Mac model (= ROM base name): MacPlus, MacSE, MacII, MacIIx,\n"
			"                   Classic, PB100, SEFDHD, Mac128K, Mac512Ke, MacPlusKanji,\n"
			"                   Twig43, Twiggy  (default: MacII; --headless has no default and\n"
			"                   needs --model or a .mac file)\n"
			"  --rom=PATH       Path to ROM file (auto-detected from model if omitted)\n"
			"  --romdir=DIR     Directory to search for ROM files\n"
			"  --ram=SIZE       RAM size: 1M, 2M, 4M, 8M (default: model-specific)\n"
			"  --screen=WxHxD   Screen size: 512x342x1, 640x480x8, etc.\n"
			"  --speed=N        Emulation speed: 0 (1x), 1 (2x), 2 (4x), 3 (8x), 4 (16x), 5 (32x),\n"
			"                   or max / 255 (unthrottled)\n"
			"  --scale=N        Window scale factor (default: 2)\n"
			"  --fullscreen     Start in fullscreen mode\n"
			"  --headless       Run without GUI (for testing/automation)\n"
			"  --silent         Disable audio output\n"
			"  --trace-traps    Enable hierarchical A-line trap tracing to stderr\n"
			"  --report-odd-access  Report word and long accesses at odd addresses (68000 models)\n"
			"  --diag=LIST      Enable diagnostic traces (comma-separated: %s)\n"
			"  --debugger       Start with debugger prompt (paused at first instruction)\n"
			"  --dbg-script=FILE  Execute .dbg script at debugger startup (repeatable)\n"
			"  --debugserver[=PATH] Start debug server on Unix socket\n"
			"  --title=TEXT     Window title\n"
			"  --record=PATH    Record golden file for non-regression testing\n"
			"  --verify=PATH    Verify against golden file (exit 0=pass, 1=fail)\n"
			"  --trace=PATH     Write CPU+IO text trace to file\n"
			"  --trace-cpu=PATH Write CPU-only text trace to file\n"
			"  --snapshot-interval=N  Instructions between snapshots (default: 100000)\n"
			"  --max-instructions=N   Instruction budget (default: 20000000)\n"
			"  --serial-a=MODE  Modem port backend: loopback, file:tx=PATH[,rx=PATH], pty, slip\n"
			"  --serial-b=MODE  Printer port backend (same modes as --serial-a)\n"
			"  --scsiN=TYPE     Attach a SCSI target at ID N (0-6): daynaport[,multiframe], none\n"
			"                   (multiframe is EXPERIMENTAL: not verified against real software)\n"
			"                   (compact Macs only; refused on the Mac II family)\n"
			"  --eth=SPEC       Ethernet backend for a DaynaPORT: slirp[,hostfwd=tcp:[HOSTIP]:HOSTPORT-GUESTIP:GUESTPORT],\n"
			"                   hub:HOST:PORT[,key=FILE] (join an ethhub virtual LAN over UDP; key=FILE is the\n"
			"                   hub's shared secret, env MAXIVMAC_HUB_KEY_FILE), none\n"
			"                   Default: slirp interactively; none (cable out) with --headless or\n"
			"                   --dbg-script, so scripted runs stay repeatable.  Give --eth=slirp for\n"
			"                   a live link there.  Forwards listen on 127.0.0.1 unless HOSTIP is given.\n"
			"  --eth-mac=MAC    DaynaPORT MAC address (default 02:6d:78:76:6d:01; a random\n"
			"                   02:6d:78:xx:xx:xx on a hub, so emulators sharing one do not collide)\n"
			"  --eth-latency=D  Minimum delay of received frames on the emulated clock\n"
			"                   (default 10ms; e.g. 500us, 1s; 0 = off)\n"
			"  --net-redir=SPEC Port forward for slirp (SLIP or --eth): tcp:[hostip:]hostport:guestip:guestport\n"
			"                   Loopback only unless hostip is given (0.0.0.0 = every interface).\n"
			"                   (--slip-redir is an alias that, as upstream, listens on all interfaces)\n"
			"  --disk-snapshot  Never write to disk images: the guest works on a temporary copy of each\n"
			"                   (discarded at exit; makes repeated runs on one image identical)\n"
			"  --shared=PATH    Mount host directory as shared drive (repeatable)\n"
			"  -h, --help       Show this help\n"
			"\n"
			"Exit status: 0 success, 1 script failed, 2 bad option or script command,\n"
			"  3 start-up failed (ROM, disk, network), 4 a script wait timed out.\n"
			"  A script's own `exit N` sets the status to N.\n"
			"\n"
			"ROM auto-detection searches: ./<MODEL>.ROM, <romdir>/<MODEL>.ROM, roms/<MODEL>.ROM\n"
			"\n"
			"Examples:\n"
			"  %s --model=MacII system7.img\n"
			"  %s --model=MacPlus disk.img\n",
			progname, diagList.c_str(), progname, progname);
}

[[noreturn]] static void BadUsage(const std::string &what)
{
	std::fprintf(stderr, "Error: %s\n", what.c_str());
	std::exit(kExitBadUsage);
}

/* The values of the network, serial and SCSI options, checked before anything
   starts: a misspelt one must not be quietly dropped. */
static void CheckEthOptions(const LaunchConfig &lc)
{
	std::string err;
	if (!lc.eth.empty())
	{
		EthSpec spec;
		if (!parseEthSpec(lc.eth, spec, err) || !checkEthSpec(spec, err)) BadUsage("--eth=" + lc.eth + ": " + err);
	}
	std::array<uint8_t, 6> mac;
	if (!lc.ethMac.empty() && !parseMac(lc.ethMac, mac))
		BadUsage("bad --eth-mac '" + lc.ethMac + "' (need a unicast xx:xx:xx:xx:xx:xx)");
	uint64_t units = 0;
	if (!lc.ethLatency.empty() && !parseEthLatency(lc.ethLatency, 1'000'000, units, err)) BadUsage(err);
	for (const auto &r : lc.netRedirs)
	{
		HostFwdSpec f;
		if (!parseNetRedir(r, f))
			BadUsage("bad --net-redir '" + r + "' (expected tcp:[HOSTIP:]HOSTPORT:GUESTIP:GUESTPORT)");
	}
}

static void CheckPortOptions(const LaunchConfig &lc)
{
	for (const std::string *mode : {&lc.serialA, &lc.serialB})
	{
		if (!mode->empty() && *mode != "loopback" && *mode != "pty" && *mode != "slip" &&
			mode->compare(0, 5, "file:") != 0)
			BadUsage("unknown serial mode '" + *mode + "' (loopback, file:tx=PATH,rx=PATH, pty, slip)");
	}
	for (size_t id = 0; id < lc.scsiTargets.size(); ++id)
	{
		const std::string &t = lc.scsiTargets[id];
		if (!t.empty() && t != "none" && t != "daynaport" && t != "daynaport,multiframe")
			BadUsage("unknown --scsi" + std::to_string(id) + " '" + t + "' (daynaport[,multiframe] or none)");
	}
}

static bool IsScsiOption(const char *arg)
{
	return strncmp(arg, "--scsi", 6) == 0 && arg[6] >= '0' && arg[6] <= '6';
}

// The fork's options that need a value, written without the "=".
static bool TakesSeparateValue(const char *arg)
{
	for (const char *name : {"--eth", "--eth-mac", "--eth-latency", "--net-redir", "--slip-redir"})
		if (strcmp(arg, name) == 0) return true;
	return IsScsiOption(arg) && arg[7] == '\0';
}

// The fork's networking and SCSI options, in their "--opt=value" form.
static bool ParseNetworkOption(LaunchConfig &lc, const char *arg)
{
	if (strncmp(arg, "--net-redir=", 12) == 0)
	{
		lc.netRedirs.push_back(arg + 12);
		return true;
	}
	if (strncmp(arg, "--slip-redir=", 13) == 0) // former name of --net-redir
	{
		lc.netRedirs.push_back(legacyRedirAllInterfaces(arg + 13)); // upstream: all interfaces
		return true;
	}
	if (strncmp(arg, "--eth=", 6) == 0)
	{
		lc.eth = arg + 6;
		return true;
	}
	if (strncmp(arg, "--eth-mac=", 10) == 0)
	{
		lc.ethMac = arg + 10;
		return true;
	}
	if (strncmp(arg, "--eth-latency=", 14) == 0)
	{
		lc.ethLatency = arg + 14;
		return true;
	}
	if (IsScsiOption(arg) && arg[7] == '=')
	{
		lc.scsiTargets[arg[6] - '0'] = arg + 8;
		return true;
	}
	return false;
}

// The checks and notes that need the whole command line.
static void FinishLaunchConfig(LaunchConfig &lc, const std::string &badModel)
{
	if (!badModel.empty())
	{
		if (lc.unattended()) BadUsage("unknown model '" + badModel + "'");
		fprintf(stderr, "Warning: unknown model '%s', using default (MacII)\n", badModel.c_str());
	}

	CheckEthOptions(lc);
	CheckPortOptions(lc);
	lc.romOnCommandLine = !lc.romPath.empty();
	lc.deviceOnCommandLine = !lc.eth.empty() || !lc.netRedirs.empty() || !lc.serialA.empty() ||
							 !lc.serialB.empty() ||
							 std::any_of(lc.scsiTargets.begin(), lc.scsiTargets.end(),
										 [](const std::string &t) { return !t.empty(); });
}

/*
	Parse all command-line arguments into a LaunchConfig.
	Unrecognised arguments are treated as disk image paths.
*/
LaunchConfig ParseCommandLine(int argc, char *argv[])
{
	LaunchConfig lc;
	std::string badModel; // --model value nothing matches

	for (int i = 1; i < argc; ++i)
	{
		const char *arg = argv[i];

		// "--eth slirp" as well as "--eth=slirp", as the older options allow.
		std::string joined;
		if (TakesSeparateValue(arg))
		{
			if (i + 1 >= argc || argv[i + 1][0] == '-') BadUsage(std::string(arg) + " needs a value");
			joined = std::string(arg) + "=" + argv[++i];
			arg = joined.c_str();
		}

		if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0)
		{
			lc.help = true;
			continue;
		}
		if (strcmp(arg, "--fullscreen") == 0)
		{
			lc.fullscreen = true;
			continue;
		}
		if (strcmp(arg, "--headless") == 0)
		{
			lc.headless = true;
			continue;
		}
		if (strcmp(arg, "--disk-snapshot") == 0)
		{
			lc.diskSnapshot = true;
			continue;
		}
		if (strcmp(arg, "--silent") == 0)
		{
			lc.silent = true;
			continue;
		}
		if (strcmp(arg, "--trace-traps") == 0)
		{
			lc.traceTraps = true;
			continue;
		}
		if (strcmp(arg, "--report-odd-access") == 0)
		{
			lc.reportOddAccess = true;
			continue;
		}
		if (strncmp(arg, "--diag=", 7) == 0)
		{
			lc.diagSubsystems = arg + 7;
			continue;
		}
		if (strcmp(arg, "--debugger") == 0)
		{
			lc.debugger = true;
			lc.explicitDebugger = true;
			continue;
		}
		if (strncmp(arg, "--dbg-script=", 13) == 0)
		{
			lc.dbgScripts.emplace_back(arg + 13);
			continue;
		}
		if (strcmp(arg, "--debugserver") == 0)
		{
			lc.debugServerPath = "auto";
			continue;
		}
		if (strncmp(arg, "--debugserver=", 14) == 0)
		{
			lc.debugServerPath = arg + 14;
			continue;
		}

		// --key=value style arguments
		if (strncmp(arg, "--model=", 8) == 0)
		{
			MacModel m;
			if (ParseModelName(arg + 8, m))
			{
				lc.model = m;
				lc.modelExplicit = true;
			}
			else
			{
				badModel = arg + 8;
			}
			continue;
		}
		if (strncmp(arg, "--rom=", 6) == 0)
		{
			lc.romPath = arg + 6;
			continue;
		}
		if (strncmp(arg, "--ram=", 6) == 0)
		{
			uint32_t ramBytes = parseRAMSize(arg + 6);
			lc.ramMB = ramBytes / (1024 * 1024);
			if (lc.ramMB == 0) lc.ramMB = 1;
			continue;
		}
		if (strncmp(arg, "--screen=", 9) == 0)
		{
			uint16_t w, h;
			uint8_t d;
			if (parseScreenSpec(arg + 9, w, h, d))
			{
				lc.screenW = w;
				lc.screenH = h;
				lc.screenDepth = d;
			}
			else
			{
				fprintf(stderr, "Warning: invalid screen spec '%s'\n", arg + 9);
			}
			continue;
		}
		if (strncmp(arg, "--speed=", 8) == 0)
		{
			lc.speed = parseSpeedOption(arg + 8);
			continue;
		}
		if (strncmp(arg, "--scale=", 8) == 0)
		{
			lc.scale = parseIntOption("--scale", arg + 8, 1, 16, 0);
			continue;
		}
		if (strncmp(arg, "--log-start=", 12) == 0)
		{
			lc.logStart = (uint32_t)strtoul(arg + 12, nullptr, 10);
			continue;
		}
		if (strncmp(arg, "--log-count=", 12) == 0)
		{
			lc.logCount = (uint32_t)strtoul(arg + 12, nullptr, 10);
			continue;
		}
		if (strncmp(arg, "--record=", 9) == 0)
		{
			lc.recordPath = arg + 9;
			lc.headless = true;
			continue;
		}
		if (strncmp(arg, "--verify=", 9) == 0)
		{
			lc.verifyPath = arg + 9;
			lc.headless = true;
			continue;
		}
		if (strncmp(arg, "--trace=", 8) == 0)
		{
			lc.tracePath = arg + 8;
			continue;
		}
		if (strncmp(arg, "--trace-cpu=", 12) == 0)
		{
			lc.traceCpuPath = arg + 12;
			continue;
		}
		if (strncmp(arg, "--snapshot-interval=", 20) == 0)
		{
			lc.snapshotInterval = (uint32_t)strtoul(arg + 20, nullptr, 10);
			continue;
		}
		if (strncmp(arg, "--max-instructions=", 19) == 0)
		{
			lc.maxInstructions = (uint64_t)strtoull(arg + 19, nullptr, 10);
			continue;
		}
		if (strncmp(arg, "--title=", 8) == 0)
		{
			lc.title = arg + 8;
			continue;
		}
		if (strncmp(arg, "--romdir=", 9) == 0)
		{
			lc.romDir = arg + 9;
			continue;
		}
		if (strncmp(arg, "--serial-a=", 11) == 0)
		{
			lc.serialA = arg + 11;
			continue;
		}
		if (strncmp(arg, "--serial-b=", 11) == 0)
		{
			lc.serialB = arg + 11;
			continue;
		}
		if (ParseNetworkOption(lc, arg)) continue;
		if (strncmp(arg, "--shared=", 9) == 0)
		{
			lc.sharedDirs.push_back(arg + 9);
			continue;
		}

		// --key value (separate token) style
		if (strcmp(arg, "--model") == 0 && i + 1 < argc)
		{
			MacModel m;
			if (ParseModelName(argv[++i], m))
			{
				lc.model = m;
				lc.modelExplicit = true;
			}
			else
			{
				badModel = argv[i];
			}
			continue;
		}
		if (strcmp(arg, "--rom") == 0 && i + 1 < argc)
		{
			lc.romPath = argv[++i];
			continue;
		}
		if (strcmp(arg, "--ram") == 0 && i + 1 < argc)
		{
			uint32_t ramBytes = parseRAMSize(argv[++i]);
			lc.ramMB = ramBytes / (1024 * 1024);
			if (lc.ramMB == 0) lc.ramMB = 1;
			continue;
		}
		if (strcmp(arg, "--screen") == 0 && i + 1 < argc)
		{
			uint16_t w, h;
			uint8_t d;
			if (parseScreenSpec(argv[++i], w, h, d))
			{
				lc.screenW = w;
				lc.screenH = h;
				lc.screenDepth = d;
			}
			else
			{
				fprintf(stderr, "Warning: invalid screen spec '%s'\n", argv[i]);
			}
			continue;
		}
		if (strcmp(arg, "--speed") == 0 && i + 1 < argc)
		{
			lc.speed = parseSpeedOption(argv[i + 1]);
			++i;
			continue;
		}
		if (strcmp(arg, "--scale") == 0 && i + 1 < argc)
		{
			lc.scale = parseIntOption("--scale", argv[i + 1], 1, 16, 0);
			++i;
			continue;
		}
		if (strcmp(arg, "--title") == 0 && i + 1 < argc)
		{
			lc.title = argv[++i];
			continue;
		}
		if (strcmp(arg, "--romdir") == 0 && i + 1 < argc)
		{
			lc.romDir = argv[++i];
			continue;
		}
		if (strcmp(arg, "--log-start") == 0 && i + 1 < argc)
		{
			lc.logStart = (uint32_t)strtoul(argv[++i], nullptr, 10);
			continue;
		}
		if (strcmp(arg, "--log-count") == 0 && i + 1 < argc)
		{
			lc.logCount = (uint32_t)strtoul(argv[++i], nullptr, 10);
			continue;
		}
		if (strcmp(arg, "--shared") == 0 && i + 1 < argc)
		{
			lc.sharedDirs.push_back(argv[++i]);
			continue;
		}

		// Reject unknown flags
		if (arg[0] == '-')
		{
			fprintf(stderr, "Error: unknown option '%s'\n\n", arg);
			PrintUsage(argv[0]);
			std::exit(kExitBadUsage);
		}

		// Positional .mac file → direct launch
		{
			size_t len = std::strlen(arg);
			if (len >= 4 && std::strcmp(arg + len - 4, ".mac") == 0)
			{
				lc.macFilePath = arg;
				continue;
			}
		}

		// Positional arguments are disk image paths
		lc.diskPaths.push_back(arg);
	}

	if (lc.debugger && !lc.debugServerPath.empty())
	{
		std::fprintf(stderr, "Error: --debugger and --debugserver are mutually exclusive\n");
		std::exit(kExitBadUsage);
	}

	/* --dbg-script implies --debugger (unless --debugserver is active) */
	if (!lc.dbgScripts.empty() && !lc.debugger && lc.debugServerPath.empty()) lc.debugger = true;

	FinishLaunchConfig(lc, badModel);

	return lc;
}

// Apply launch overrides (RAM, screen, depth) to the base model config.
MachineConfig BuildMachineConfig(const LaunchConfig &launch)
{
	MachineConfig config = MachineConfigForModel(launch.model);

	// Apply overrides from command line
	if (launch.ramMB > 0)
	{
		uint32_t totalRAM = launch.ramMB * 1024 * 1024;
		if (config.ramBSize > 0)
		{
			// Two-bank model (Mac II): split evenly
			config.ramASize = totalRAM / 2;
			config.ramBSize = totalRAM / 2;
		}
		else
		{
			config.ramASize = totalRAM;
		}
	}

	if (launch.screenW > 0 && launch.screenH > 0)
	{
		config.screenWidth = launch.screenW;
		config.screenHeight = launch.screenH;
	}
	if (launch.screenDepth != LaunchConfig::kScreenDepthDefault)
	{
		config.screenDepth = launch.screenDepth;
	}

	/*
		Compact Macs (128K through Classic) normally share the
		framebuffer with main RAM.  When a non-default screen size
		is requested the ROM screen-hack patches ScrnBase to point
		at kVidMem_Base (0x00540000), which is outside main RAM.
		Allocate separate video memory so that address is mapped.
	*/
	if (!config.includeVidMem && !config.isIIFamily() && config.model != MacModel::PB100)
	{
		bool needScreenHack = config.screenWidth != 512 || config.screenHeight != 342;
		if (needScreenHack)
		{
			uint32_t fbSize =
				(((uint32_t)config.screenWidth * config.screenHeight << config.screenDepth) + 7) >>
				3;
			/* Round up to next power of two */
			fbSize--;
			fbSize |= fbSize >> 1;
			fbSize |= fbSize >> 2;
			fbSize |= fbSize >> 4;
			fbSize |= fbSize >> 8;
			fbSize |= fbSize >> 16;
			fbSize++;
			if (fbSize < 0x4000) fbSize = 0x4000;
			config.includeVidMem = true;
			config.vidMemSize = fbSize;
		}
	}

	/*
		Mac II family: ensure vidMemSize is large enough for the
		largest classic resolution (1152×870) at 32 bpp.
		All resolutions share a single VRAM pool; the card
		advertises multiple resolutions and the user can switch
		between them at runtime.
	*/
	if (config.includeVidMem && config.isIIFamily())
	{
		/* Largest classic resolution the card will advertise */
		const uint32_t maxResW = 1152;
		const uint32_t maxResH = 870;
		/* Always size for 32 bpp (depth 5) so all depths fit */
		uint32_t fbSize = maxResW * maxResH * 4;
		/* Round up to next power of two */
		fbSize--;
		fbSize |= fbSize >> 1;
		fbSize |= fbSize >> 2;
		fbSize |= fbSize >> 4;
		fbSize |= fbSize >> 8;
		fbSize |= fbSize >> 16;
		fbSize++;
		if (fbSize > config.vidMemSize) config.vidMemSize = fbSize;
	}

	return config;
}

EmulatorConfig BuildEmulatorConfig(const LaunchConfig &launch)
{
	EmulatorConfig ec;
	if (launch.fullscreen) ec.fullscreen = true;
	if (launch.silent) ec.soundEnabled = false;
	if (launch.speed >= 0) ec.speed = launch.speed;
	if (launch.scale > 0) ec.windowScale = launch.scale;
	return ec;
}

const char *ModelToString(MacModel model)
{
	const ModelDef *def = ModelDefFor(model);
	assert(def && "ModelToString: no ModelDef for model");
	return def->name.data();
}

const char *DefaultRomFileName(MacModel model)
{
	static char buf[64];
	snprintf(buf, sizeof(buf), "%s.ROM", ModelToString(model));
	return buf;
}

static bool fileExists(const std::string &path)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (f)
	{
		fclose(f);
		return true;
	}
	return false;
}

/*
	Search CWD, romDir, and ~/roms/ for the g_rom file.
	Returns the model-default filename if no explicit path given.
*/
std::string ResolveRomPath(const std::string &romPath, MacModel model, const std::string &romDir)
{
	if (!romPath.empty()) return romPath;

	const char *name = DefaultRomFileName(model);

	// Try CWD/<name>
	std::string p = name;
	if (fileExists(p)) return p;

	// Try <romDir>/<name>
	if (!romDir.empty())
	{
		p = romDir + "/" + name;
		if (fileExists(p)) return p;
	}

	// Try data/roms/<name> (new primary path)
	p = std::string("data/roms/") + name;
	if (fileExists(p)) return p;
	p = ResolveDataPath(std::string("data/roms/") + name);
	if (fileExists(p)) return p;

	// Try roms/<name> (legacy fallback)
	p = std::string("roms/") + name;
	if (fileExists(p)) return p;

	return {};
}

LaunchConfig LaunchConfigFromMacEntry(const MacFileEntry &entry, std::string_view dataDir)
{
	LaunchConfig lc;
	lc.model = entry.model;
	lc.modelExplicit = true;
	lc.romPath = entry.romPath;
	lc.ramMB = entry.ramOverrideMB;
	lc.screenW = entry.screenW;
	lc.screenH = entry.screenH;
	lc.screenDepth = entry.screenDepth;
	lc.serialA = entry.serialA;
	lc.scsiTargets = entry.scsiTargets;
	lc.eth = entry.eth;
	lc.ethMac = entry.ethMac;
	lc.ethLatency = entry.ethLatency;
	lc.netRedirs = entry.netRedirs;

	if (entry.speed >= 0) lc.speed = entry.speed;

	for (const auto &d : entry.disks)
		lc.diskPaths.push_back(ResolveMacPath(dataDir, d));

	for (const auto &s : entry.sharedDirs)
		lc.sharedDirs.push_back(ResolveMacPath(dataDir, s));

	return lc;
}
