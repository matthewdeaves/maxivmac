/*
	config_loader.cpp

	Command-line argument parsing and MachineConfig construction.
*/

#include "core/config_loader.h"
#include "core/exit_status.h"
#include <array>
#include <set>
#include "core/model_defs.h"
#include "core/diag.h"
#include "util/data_path.h"
#include "config/mac_file.h"
#include "devices/eth_spec.h"
#include "core/option_parse.h"
#include <algorithm>
#include <cassert>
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
			"                   (slip is the same slirp network: see the warning at --eth)\n"
			"  --serial-b=MODE  Printer port backend (same modes as --serial-a)\n"
			"  --scsiN=TYPE     Attach a SCSI target at ID N (0-6): daynaport[,multiframe], none\n"
			"                   (multiframe is EXPERIMENTAL: not verified against real software)\n"
			"                   (compact Macs only; refused on the Mac II family)\n"
			"  --eth=SPEC       Ethernet backend for a DaynaPORT: none, slirp[,hostfwd=FWD...] or\n"
			"                   hub[:HOST:PORT][,key=FILE] (join an ethhub virtual LAN over UDP; bare\n"
			"                   'hub' is 127.0.0.1:5555; key=FILE is the hub's shared secret, env\n"
			"                   MAXIVMAC_HUB_KEY_FILE).  FWD is tcp|udp:[HOSTIP]:HOSTPORT-[GUESTIP]:GUESTPORT\n"
			"                   (QEMU's spelling of --net-redir, e.g. tcp::2323-:23)\n"
			"                   WARNING: a slirp guest reaches services on this host's loopback, and hub\n"
			"                   traffic is not encrypted: use them with software and networks you trust.\n"
			"                   Default: slirp interactively; none (cable out) with --headless or\n"
			"                   --dbg-script, so scripted runs stay repeatable.  Give --eth=slirp for\n"
			"                   a live link there.  Forwards listen on 127.0.0.1 unless HOSTIP is given.\n"
			"  --eth-mac=MAC    DaynaPORT MAC address (default 02:6d:78:76:6d:01; a random\n"
			"                   02:6d:78:xx:xx:xx on a hub, so emulators sharing one do not collide)\n"
			"  --eth-latency=D  Minimum delay of received frames on the emulated clock\n"
			"                   (default 10ms; e.g. 500us, 1s; 0 = off)\n"
			"  --net-redir=SPEC Port forward for slirp (SLIP or --eth): tcp|udp:[HOSTIP:]HOSTPORT:GUESTIP:GUESTPORT\n"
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
			"Without --rom, <MODEL>.ROM (e.g. MacSE.ROM) is looked for in the current directory, then\n"
			"--romdir, data/roms/ (under the current directory, MAXIVMAC_ROOT or beside the program)\n"
			"and roms/.\n"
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

/* The values of the network, serial and SCSI options. */
static std::string CheckEthValues(const LaunchConfig &lc)
{
	std::string err;
	if (!lc.eth.empty())
	{
		EthSpec spec;
		if (!parseEthSpec(lc.eth, spec, err) || !checkEthSpec(spec, err))
			return "--eth=" + lc.eth + ": " + err;
	}
	std::array<uint8_t, 6> mac;
	if (!lc.ethMac.empty() && !parseMac(lc.ethMac, mac))
		return "bad --eth-mac '" + lc.ethMac + "' (need a unicast xx:xx:xx:xx:xx:xx)";
	uint64_t units = 0;
	if (!lc.ethLatency.empty() && !parseEthLatency(lc.ethLatency, 1'000'000, units, err))
		return err;
	for (const auto &r : lc.netRedirs)
	{
		HostFwdSpec f;
		if (!parseNetRedir(r, f))
			return "bad --net-redir '" + r + "' (expected tcp:[HOSTIP:]HOSTPORT:GUESTIP:GUESTPORT)";
	}
	return {};
}

static std::string CheckPortValues(const LaunchConfig &lc)
{
	for (const std::string *mode : {&lc.serialA, &lc.serialB})
	{
		if (!mode->empty() && *mode != "loopback" && *mode != "pty" && *mode != "slip" &&
			mode->compare(0, 5, "file:") != 0)
			return "unknown serial mode '" + *mode +
				   "' (loopback, file:tx=PATH,rx=PATH, pty, slip)";
#if !HAVE_SLIRP
		if (*mode == "slip") return "--serial: this build has no libslirp, so no SLIP";
#endif
	}
	for (size_t id = 0; id < lc.scsiTargets.size(); ++id)
	{
		ScsiSpec spec;
		std::string err;
		if (!ParseScsiSpec(lc.scsiTargets[id], spec, err))
			return "--scsi" + std::to_string(id) + ": " + err;
	}
	return {};
}

/* Options that only act through something else: refused without it. */
static std::string CheckDependencies(const LaunchConfig &lc)
{
	const bool adapter = std::any_of(lc.scsiTargets.begin(), lc.scsiTargets.end(),
									 [](const std::string &t) { return t.starts_with("daynaport"); });
	const bool slip = lc.serialA == "slip" || lc.serialB == "slip";
	const bool ethAsked = !lc.eth.empty() && lc.eth != "none"; // "none" asks for nothing
	if (!adapter && (ethAsked || !lc.ethMac.empty() || !lc.ethLatency.empty()))
		return "--eth, --eth-mac and --eth-latency need a network adapter (--scsi4=daynaport)";
	if (!lc.netRedirs.empty() && !slip)
	{
		/* the DaynaPORT forwards only through slirp, which scripted runs do
		   not get unless they ask */
		const bool slirp = lc.eth.starts_with("slirp") || (lc.eth.empty() && !lc.unattended());
		if (!adapter || !slirp)
			return "--net-redir needs --serial-a=slip, or --scsiN=daynaport with --eth=slirp";
	}
	if (lc.reportOddAccess && lc.modelExplicit && MachineConfigForModel(lc.model).use68020)
		return std::string("--report-odd-access is for the 68000 models; the ") +
			   ModelToString(lc.model) + " has a 68020";
	return {};
}

std::string CheckLaunchConfig(const LaunchConfig &lc)
{
	std::string err = CheckEthValues(lc);
	if (err.empty()) err = CheckPortValues(lc);
	if (err.empty()) err = CheckDependencies(lc);
	return err;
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

	/* What one option needs from another can only be judged once a .mac file
	   has had its say: see SetLaunchConfig() */
	std::string err = CheckEthValues(lc);
	if (err.empty()) err = CheckPortValues(lc);
	if (err.empty() && lc.macFilePath.empty() && lc.modelExplicit) err = CheckDependencies(lc);
	if (!err.empty()) BadUsage(err);
	lc.romOnCommandLine = !lc.romPath.empty();
	lc.deviceOnCommandLine = !lc.eth.empty() || !lc.netRedirs.empty() || !lc.serialA.empty() ||
							 !lc.serialB.empty() ||
							 std::any_of(lc.scsiTargets.begin(), lc.scsiTargets.end(),
										 [](const std::string &t) { return !t.empty(); });
}

/* The options that are on by being named. */
static bool ParseModeOption(LaunchConfig &lc, const char *arg)
{
	static constexpr struct
	{
		const char *name;
		bool LaunchConfig::*flag;
	} kFlags[] = {
		{"--fullscreen", &LaunchConfig::fullscreen},
		{"--headless", &LaunchConfig::headless},
		{"--disk-snapshot", &LaunchConfig::diskSnapshot},
		{"--silent", &LaunchConfig::silent},
		{"--trace-traps", &LaunchConfig::traceTraps},
		{"--report-odd-access", &LaunchConfig::reportOddAccess},
	};
	for (const auto &f : kFlags)
		if (strcmp(arg, f.name) == 0)
		{
			lc.*f.flag = true;
			return true;
		}
	if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0)
		lc.help = true;
	else if (strcmp(arg, "--debugger") == 0)
		lc.debugger = lc.explicitDebugger = true;
	else if (strcmp(arg, "--debugserver") == 0)
		lc.debugServerPath = "auto";
	else
		return false;
	return true;
}

struct ValueOption
{
	const char *name;
	bool (*set)(LaunchConfig &lc, const std::string &v, std::string &badModel, std::string &err);
	bool repeatable;
};

template <std::string LaunchConfig::*Field>
static bool SetText(LaunchConfig &lc, const std::string &v, std::string &, std::string &)
{
	lc.*Field = v;
	return true;
}

template <std::string LaunchConfig::*Field> // implies --headless
static bool SetGoldenPath(LaunchConfig &lc, const std::string &v, std::string &, std::string &)
{
	lc.*Field = v;
	lc.headless = true;
	return true;
}

template <typename T, T LaunchConfig::*Field, uint64_t Lo, uint64_t Hi>
static bool SetNumber(LaunchConfig &lc, const std::string &v, std::string &, std::string &err)
{
	uint64_t n = 0;
	if (!ParseWholeNumber(v, Lo, Hi, n))
	{
		err = "need a number from " + std::to_string(Lo) + " to " + std::to_string(Hi) + ", not '" +
			  v + "'";
		return false;
	}
	lc.*Field = static_cast<T>(n);
	return true;
}

static const ValueOption *FindValueOption(const std::string &name)
{
	static const ValueOption kOptions[] = {
		{"--model",
		 [](LaunchConfig &lc, const std::string &v, std::string &badModel, std::string &) {
			 MacModel m;
			 if (ParseModelName(v, m))
			 {
				 lc.model = m;
				 lc.modelExplicit = true;
			 }
			 else
				 badModel = v; // only fatal when unattended
			 return true;
		 },
		 false},
		{"--ram",
		 [](LaunchConfig &lc, const std::string &v, std::string &, std::string &err) {
			 return ParseRamMB(v, true, lc.ramMB, err);
		 },
		 false},
		{"--speed",
		 [](LaunchConfig &lc, const std::string &v, std::string &, std::string &err) {
			 return ParseSpeed(v, lc.speed, err);
		 },
		 false},
		{"--screen",
		 [](LaunchConfig &lc, const std::string &v, std::string &, std::string &err) {
			 return ParseScreen(v, lc.screenW, lc.screenH, lc.screenDepth, err);
		 },
		 false},
		{"--scale", SetNumber<int, &LaunchConfig::scale, 1, 16>, false},
		{"--log-start", SetNumber<uint32_t, &LaunchConfig::logStart, 0, UINT32_MAX>, false},
		{"--log-count", SetNumber<uint32_t, &LaunchConfig::logCount, 1, UINT32_MAX>, false},
		{"--snapshot-interval",
		 SetNumber<uint32_t, &LaunchConfig::snapshotInterval, 1, UINT32_MAX>, false},
		{"--max-instructions",
		 SetNumber<uint64_t, &LaunchConfig::maxInstructions, 1, UINT64_MAX>, false},
		{"--rom", SetText<&LaunchConfig::romPath>, false},
		{"--romdir", SetText<&LaunchConfig::romDir>, false},
		{"--title", SetText<&LaunchConfig::title>, false},
		{"--diag", SetText<&LaunchConfig::diagSubsystems>, false},
		{"--debugserver", SetText<&LaunchConfig::debugServerPath>, false},
		{"--serial-a", SetText<&LaunchConfig::serialA>, false},
		{"--serial-b", SetText<&LaunchConfig::serialB>, false},
		{"--trace", SetText<&LaunchConfig::tracePath>, false},
		{"--trace-cpu", SetText<&LaunchConfig::traceCpuPath>, false},
		{"--record", SetGoldenPath<&LaunchConfig::recordPath>, false},
		{"--verify", SetGoldenPath<&LaunchConfig::verifyPath>, false},
		{"--dbg-script",
		 [](LaunchConfig &lc, const std::string &v, std::string &, std::string &) {
			 lc.dbgScripts.push_back(v);
			 return true;
		 },
		 true},
		{"--shared",
		 [](LaunchConfig &lc, const std::string &v, std::string &, std::string &) {
			 lc.sharedDirs.push_back(v);
			 return true;
		 },
		 true},
	};
	for (const auto &o : kOptions)
		if (name == o.name) return &o;
	return nullptr;
}

/*
	Parse all command-line arguments into a LaunchConfig.
	Unrecognised arguments are treated as disk image paths.
*/
LaunchConfig ParseCommandLine(int argc, char *argv[])
{
	LaunchConfig lc;
	std::string badModel; // --model value nothing matches
	std::set<std::string> seen; // options that may be given only once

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

		const std::string_view whole = arg;
		if (whole.starts_with("--") && whole.ends_with("="))
			BadUsage(std::string(whole.substr(0, whole.size() - 1)) + " needs a value");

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

		if (ParseModeOption(lc, arg)) continue;
		const std::string_view given = arg;
		const std::string key(given.substr(0, given.find('=')));
		if (ParseNetworkOption(lc, arg))
		{
			if (key != "--net-redir" && key != "--slip-redir" && !seen.insert(key).second)
				BadUsage(key + " is given twice");
			continue;
		}

		// Every other option takes a value: "--key=value" or "--key value"
		if (arg[0] == '-' && arg[1] == '-')
		{
			const std::string_view text = arg;
			const size_t eq = text.find('=');
			const std::string name(text.substr(0, eq));
			const ValueOption *opt = FindValueOption(name);
			if (opt)
			{
				std::string value;
				if (eq != std::string_view::npos)
					value = text.substr(eq + 1);
				else if (i + 1 < argc && argv[i + 1][0] != '-')
					value = argv[++i];
				if (value.empty()) BadUsage(name + " needs a value");
				if (!opt->repeatable && !seen.insert(name).second)
					BadUsage(name + " is given twice");
				std::string err;
				if (!opt->set(lc, value, badModel, err)) BadUsage(name + ": " + err);
				continue;
			}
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
				if (!lc.macFilePath.empty()) BadUsage("only one .mac file can be given");
				lc.macFilePath = arg;
				continue;
			}
		}

		// Positional arguments are disk image paths
		if (!arg[0]) BadUsage("an empty argument is not a disk image");
		lc.diskPaths.push_back(arg);
	}

	if (lc.debugger && !lc.debugServerPath.empty())
	{
		std::fprintf(stderr, "Error: --debugger and --debugserver are mutually exclusive\n");
		std::exit(kExitBadUsage);
	}

	/* --dbg-script implies --debugger (unless --debugserver is active) */
	if (!lc.dbgScripts.empty() && !lc.debugger && lc.debugServerPath.empty()) lc.debugger = true;

	if (!lc.recordPath.empty() && !lc.verifyPath.empty())
		BadUsage("--record and --verify cannot be used together");
	if (!lc.verifyPath.empty() && lc.speed >= 0)
		BadUsage("--speed cannot be used with --verify (the golden file gives it)");
	if ((lc.logStart != 0) && lc.logCount == 0) BadUsage("--log-start needs --log-count");
	if (lc.recordPath.empty() && lc.verifyPath.empty() && lc.tracePath.empty() &&
		lc.traceCpuPath.empty() && (lc.snapshotInterval || lc.maxInstructions))
		BadUsage("--snapshot-interval and --max-instructions need --record, --verify or --trace");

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

LaunchConfig MergeLaunchConfig(const LaunchConfig &commandLine, const LaunchConfig &entry)
{
	LaunchConfig lc = commandLine;
	lc.model = entry.model;
	lc.modelExplicit = entry.modelExplicit;
	auto take = [](std::string &to, const std::string &from) {
		if (to.empty()) to = from;
	};
	take(lc.romPath, entry.romPath);
	take(lc.serialA, entry.serialA);
	take(lc.serialB, entry.serialB);
	take(lc.eth, entry.eth);
	take(lc.ethMac, entry.ethMac);
	take(lc.ethLatency, entry.ethLatency);
	for (size_t i = 0; i < lc.scsiTargets.size(); ++i)
		take(lc.scsiTargets[i], entry.scsiTargets[i]);
	if (lc.ramMB == 0) lc.ramMB = entry.ramMB;
	if (lc.speed < 0) lc.speed = entry.speed;
	if (lc.screenW == 0) lc.screenW = entry.screenW;
	if (lc.screenH == 0) lc.screenH = entry.screenH;
	if (lc.screenDepth == LaunchConfig::kScreenDepthDefault) lc.screenDepth = entry.screenDepth;
	/* the .mac file's first disk stays the one that boots */
	lc.diskPaths = entry.diskPaths;
	lc.diskPaths.insert(lc.diskPaths.end(), commandLine.diskPaths.begin(),
						commandLine.diskPaths.end());
	lc.sharedDirs = entry.sharedDirs;
	lc.sharedDirs.insert(lc.sharedDirs.end(), commandLine.sharedDirs.begin(),
						 commandLine.sharedDirs.end());
	lc.netRedirs = entry.netRedirs;
	lc.netRedirs.insert(lc.netRedirs.end(), commandLine.netRedirs.begin(),
						commandLine.netRedirs.end());
	return lc;
}
