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
#include "core/ram_sizes.h"
#include "core/state_recorder.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <string>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <span>
#include <tuple>
#include <string_view>

static std::string toLower(const std::string &s)
{
	std::string result = s;
	std::transform(result.begin(), result.end(), result.begin(),
				   [](unsigned char c) { return std::tolower(c); });
	return result;
}

/* "Twig43, Twiggy, ..." */
static std::string ModelNames()
{
	std::string names;
	for (const auto &def : kModelDefs)
		names += (names.empty() ? "" : ", ") + std::string(def.name);
	return names;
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

/*
	The one table of launch options: the command line, a .mac file, --help and
	test/run_script_tests.sh all go by it, so an option is added here only.
*/
namespace
{
template <std::string LaunchConfig::*Field>
bool SetText(LaunchConfig &lc, const std::string &v, std::string &)
{
	lc.*Field = v;
	return true;
}

template <std::string LaunchConfig::*Field> // implies --headless
bool SetGoldenPath(LaunchConfig &lc, const std::string &v, std::string &)
{
	lc.*Field = v;
	lc.headless = true;
	return true;
}

template <std::vector<std::string> LaunchConfig::*Field>
bool AddText(LaunchConfig &lc, const std::string &v, std::string &)
{
	(lc.*Field).push_back(v);
	return true;
}

template <bool LaunchConfig::*Field>
bool SetFlag(LaunchConfig &lc, const std::string &, std::string &)
{
	lc.*Field = true;
	return true;
}

template <typename T, T LaunchConfig::*Field, uint64_t Lo, uint64_t Hi>
bool SetNumber(LaunchConfig &lc, const std::string &v, std::string &err)
{
	uint64_t n = 0; // mull-ignore: cxx_init_const, set by the parser or not used
	if (!ParseWholeNumber(v, Lo, Hi, n))
	{
		err = "need a number from " + std::to_string(Lo) + " to " + std::to_string(Hi) + ", not '" +
			  v + "'";
		return false;
	}
	lc.*Field = static_cast<T>(n);
	return true;
}

template <int Id> bool SetScsi(LaunchConfig &lc, const std::string &v, std::string &)
{
	static_assert(Id >= 0 && Id < std::tuple_size_v<decltype(lc.scsiTargets)>);
	lc.scsiTargets[Id] = v;
	return true;
}

bool SetModel(LaunchConfig &lc, const std::string &v, std::string &err)
{
	if (ParseModelName(v, lc.model)) return lc.modelExplicit = true;
	err = "unknown model '" + v + "' (" + ModelNames() + ")";
	return false;
}

bool SetDiag(LaunchConfig &lc, const std::string &v, std::string &err)
{
	DiagConfig unused;
	if (!ApplyDiagList(unused, v, err)) return false;
	lc.diagSubsystems = v;
	return true;
}

bool SetRam(LaunchConfig &lc, const std::string &v, std::string &err)
{
	return ParseRamMB(v, true, lc.ramMB, err);
}

bool SetSpeed(LaunchConfig &lc, const std::string &v, std::string &err)
{
	return ParseSpeed(v, lc.speed, err);
}

bool SetScreen(LaunchConfig &lc, const std::string &v, std::string &err)
{
	return ParseScreen(v, lc.screenW, lc.screenH, lc.screenDepth, err);
}

bool SetDebugger(LaunchConfig &lc, const std::string &, std::string &)
{
	lc.debugger = lc.explicitDebugger = true;
	return true;
}

bool SetDebugServer(LaunchConfig &lc, const std::string &v, std::string &)
{
	lc.debugServerPath = v.empty() ? "auto" : v;
	return true;
}

bool SetSlipRedir(LaunchConfig &lc, const std::string &v, std::string &) // former --net-redir
{
	lc.netRedirs.push_back(legacyRedirAllInterfaces(v)); // upstream: all interfaces
	return true;
}

using enum OptionKind;
// clang-format off
constexpr LaunchOption kLaunchOptions[] = {
	{"--model", "model", Once, SetModel, "--model=MODEL",
	 "Mac model (= ROM base name).  Without it a window opens the launcher;\n"
	 "--headless needs it or a .mac file.  One of:"},
	{"--rom", nullptr, Once, SetText<&LaunchConfig::romPath>, "--rom=PATH",
	 "Path to ROM file (auto-detected from model if omitted)"},
	{"--romdir", nullptr, Once, SetText<&LaunchConfig::romDir>, "--romdir=DIR",
	 "Directory to search for ROM files (not with a .mac file)"},
	{"--ram", "ram", Once, SetRam, "--ram=SIZE",
	 "RAM size, one the model has (default: the model's own):"},
	{"--screen", "screen", Once, SetScreen, "--screen=WxHxD",
	 "Screen size: 512x342x1, 640x480x8, etc."},
	{"--speed", "speed", Once, SetSpeed, "--speed=N",
	 "Emulation speed: 0 (1x), 1 (2x), 2 (4x), 3 (8x), 4 (16x), 5 (32x),\n"
	 "or 1x, 2x, 4x, 8x, 16x, 32x; max or 255: the same as 5"},
	{"--scale", nullptr, Once, SetNumber<int, &LaunchConfig::scale, 1, 16>, "--scale=N",
	 "Window scale factor (default: 2)"},
	{"--fullscreen", nullptr, Flag, SetFlag<&LaunchConfig::fullscreen>, "--fullscreen",
	 "Start in fullscreen mode"},
	{"--headless", nullptr, Flag, SetFlag<&LaunchConfig::headless>, "--headless",
	 "Run without GUI (for testing/automation)"},
	{"--silent", nullptr, Flag, SetFlag<&LaunchConfig::silent>, "--silent", "Disable audio output"},
	{"--trace-traps", nullptr, Flag, SetFlag<&LaunchConfig::traceTraps>, "--trace-traps",
	 "Enable hierarchical A-line trap tracing to stderr"},
	{"--report-odd-access", nullptr, Flag, SetFlag<&LaunchConfig::reportOddAccess>,
	 "--report-odd-access", "Report word and long accesses at odd addresses (68000 models)"},
	{"--diag", nullptr, Once, SetDiag, "--diag=LIST",
	 "Enable diagnostic traces: all, or names with commas between:"},
	{"--debugger", nullptr, Flag, SetDebugger, "--debugger",
	 "Start with debugger prompt (paused at first instruction)"},
	{"--dbg-script", nullptr, Repeated, AddText<&LaunchConfig::dbgScripts>, "--dbg-script=FILE",
	 "Execute .dbg script at debugger startup (repeatable)"},
	{"--debugserver", nullptr, OptionalValue, SetDebugServer, "--debugserver[=PATH]",
	 "Start debug server on Unix socket"},
	{"--title", nullptr, Once, SetText<&LaunchConfig::title>, "--title=TEXT", "Window title"},
	{"--record", nullptr, Once, SetGoldenPath<&LaunchConfig::recordPath>, "--record=PATH",
	 "Record golden file for non-regression testing"},
	{"--verify", nullptr, Once, SetGoldenPath<&LaunchConfig::verifyPath>, "--verify=PATH",
	 "Verify against golden file (exit 0=pass, 1=fail)"},
	{"--trace", nullptr, Once, SetText<&LaunchConfig::tracePath>, "--trace=PATH",
	 "Write CPU+IO text trace to file"},
	{"--trace-cpu", nullptr, Once, SetText<&LaunchConfig::traceCpuPath>, "--trace-cpu=PATH",
	 "Write CPU-only text trace to file"},
	{"--snapshot-interval", nullptr, Once,
	 SetNumber<uint32_t, &LaunchConfig::snapshotInterval, 1, UINT32_MAX>, "--snapshot-interval=N",
	 "Instructions between snapshots"},
	{"--max-instructions", nullptr, Once,
	 SetNumber<uint64_t, &LaunchConfig::maxInstructions, 1, UINT64_MAX>, "--max-instructions=N",
	 "Ends a --record, --verify or --trace run here (status 5 under an unfinished script)"},
	{"--log-start", nullptr, Once, SetNumber<uint32_t, &LaunchConfig::logStart, 0, UINT32_MAX>,
	 "--log-start=N", "First instruction to log (needs --log-count)"},
	{"--log-count", nullptr, Once, SetNumber<uint32_t, &LaunchConfig::logCount, 1, UINT32_MAX>,
	 "--log-count=N", "Number of instructions to log"},
	{"--serial-a", "serial-a", Once, SetText<&LaunchConfig::serialA>, "--serial-a=MODE",
	 "Modem port backend (slip is the same slirp network: see the\n"
	 "warning at --eth), one of:"},
	{"--serial-b", nullptr, Once, SetText<&LaunchConfig::serialB>, "--serial-b=MODE",
	 "Printer port backend (same modes as --serial-a)"},
	{"--scsi0", "scsi0", Once, SetScsi<0>, "--scsiN=TYPE",
	 "Attach a SCSI target at ID N (0-6): daynaport[,multiframe], none\n"
	 "(multiframe is EXPERIMENTAL: not verified against real software)\n"
	 "(compact Macs only; refused on the Mac II family)"},
	{"--scsi1", "scsi1", Once, SetScsi<1>, nullptr, nullptr},
	{"--scsi2", "scsi2", Once, SetScsi<2>, nullptr, nullptr},
	{"--scsi3", "scsi3", Once, SetScsi<3>, nullptr, nullptr},
	{"--scsi4", "scsi4", Once, SetScsi<4>, nullptr, nullptr},
	{"--scsi5", "scsi5", Once, SetScsi<5>, nullptr, nullptr},
	{"--scsi6", "scsi6", Once, SetScsi<6>, nullptr, nullptr},
	{"--eth", "eth", Once, SetText<&LaunchConfig::eth>, "--eth=SPEC",
	 "Ethernet backend for a DaynaPORT (hub joins an ethhub virtual LAN\n"
	 "over UDP, by default at 127.0.0.1 port 5555; key=FILE is the hub's\n"
	 "shared secret, env MAXIVMAC_HUB_KEY_FILE).  FWD is "
	 "tcp|udp:[HOSTIP]:HOSTPORT-[GUESTIP]:GUESTPORT\n"
	 "(QEMU's spelling of --net-redir, e.g. tcp::2323-:23)\n"
	 "WARNING: a slirp guest reaches services on this host's loopback, and hub\n"
	 "traffic is not encrypted: use them with software and networks you trust."},
	{"--eth-mac", "eth-mac", Once, SetText<&LaunchConfig::ethMac>, "--eth-mac=MAC",
	 "DaynaPORT MAC address (default 02:6d:78:76:6d:01; a random\n"
	 "02:6d:78:xx:xx:xx on a hub, so emulators sharing one do not collide)"},
	{"--eth-latency", "eth-latency", Once, SetText<&LaunchConfig::ethLatency>, "--eth-latency=D",
	 "Minimum delay of received frames on the emulated clock\n"
	 "(e.g. 500us, 1s; 0 = off)"},
	{"--net-redir", "net-redir", Repeated, AddText<&LaunchConfig::netRedirs>, "--net-redir=SPEC",
	 "Port forward for slirp (SLIP or --eth): tcp|udp:[HOSTIP:]HOSTPORT:GUESTIP:GUESTPORT\n"
	 "Loopback only unless hostip is given (0.0.0.0 = every interface).\n"
	 "(--slip-redir is an alias that, as upstream, listens on all interfaces)"},
	{"--slip-redir", nullptr, Repeated, SetSlipRedir, nullptr, nullptr},
	{"--disk-snapshot", nullptr, Flag, SetFlag<&LaunchConfig::diskSnapshot>, "--disk-snapshot",
	 "Never write to disk images: the guest works on a temporary copy of each\n"
	 "(discarded at exit; makes repeated runs on one image identical)"},
	{"--shared", "shared", Repeated, AddText<&LaunchConfig::sharedDirs>, "--shared=PATH",
	 "Mount host directory as shared drive (repeatable)"},
	{"--help", nullptr, Flag, SetFlag<&LaunchConfig::help>, "-h, --help", "Show this help"},
};
// clang-format on

// A name or .mac key in two rows would leave the second one dead.  (`set` is not
// tested for null: GCC with -fsanitize=undefined cannot do that at compile time.)
constexpr bool OptionRowsSound()
{
	for (const auto &o : kLaunchOptions)
	{
		if (!std::string_view(o.name).starts_with("--") || !o.shown != !o.help) return false;
		for (const auto *p = &o + 1; p != std::end(kLaunchOptions); ++p)
		{
			if (std::string_view(o.name) == p->name) return false;
			if (o.macKey && p->macKey && std::string_view(o.macKey) == p->macKey) return false;
		}
	}
	return true;
}
static_assert(OptionRowsSound(), "kLaunchOptions: a bad or repeated row");
} // namespace

std::span<const LaunchOption> LaunchOptions()
{
	return kLaunchOptions;
}

const LaunchOption *FindLaunchOption(std::string_view name)
{
	for (const auto &o : kLaunchOptions)
		if (name == o.name) return &o;
	return nullptr;
}

/* "1M, 2M" for one model. */
static std::string RamSizeList(const RamSizes &sizes)
{
	std::string list;
	for (uint32_t mb = 1; mb <= kMaxRamMB; mb *= 2)
		if (sizes.has(mb)) list += (list.empty() ? "" : ", ") + std::to_string(mb) + "M";
	return list.empty() ? "fixed; --ram cannot change it" : list;
}

/* What --eth does when not given, and its forms, in this build. */
static std::string EthHelp()
{
	std::string help =
		*ethKindMissing(EthKind::Slirp)
			? "\nDefault: none (cable out): this build has no libslirp."
			: "\nDefault: slirp interactively; none (cable out) with --headless or\n"
			  "--dbg-script, so scripted runs stay repeatable.  Give --eth=slirp for\n"
			  "a live link there.  Forwards listen on 127.0.0.1 unless HOSTIP is given.";
	for (const auto &k : kEthKinds)
	{
		help += "\n  " + std::string(k.form);
		if (*ethKindMissing(k.kind)) help += "  (not in this build)";
	}
	return help;
}

/* The lists --help takes from the tables that also check the values. */
static std::string OptionList(std::string_view name)
{
	std::string list;
	if (name == "--speed") return " (default: " + std::to_string(EmulatorConfig{}.speed) + ")";
	if (name == "--eth-latency") return std::string(" (default: ") + kDefaultEthLatency + ")";
	if (name == "--snapshot-interval")
		return " (default: " + std::to_string(kDefaultSnapshotInterval) + ")";
	if (name == "--max-instructions")
		return " (default: " + std::to_string(kDefaultMaxInstructions) + ")";
	if (name == "--model") return "\n  " + ModelNames();
	if (name == "--diag") return "\n  " + DiagNames();
	if (name == "--serial-a") return "\n  " + SerialModeForms();
	if (name == "--ram")
		for (const auto &sizes : kRamSizes)
			list += std::string("\n  ") + ModelToString(sizes.model) + ": " + RamSizeList(sizes);
	if (name == "--eth") return EthHelp();
	if (name == "--net-redir" && *ethKindMissing(EthKind::Slirp))
		return "\nNot in this build: a forward needs libslirp.";
	return list;
}

/* One line of --help per option, plus the lists the program keeps elsewhere. */
static std::string OptionHelp()
{
	static constexpr size_t kColumn = 19;
	std::string out;
	for (const auto &o : kLaunchOptions)
	{
		if (!o.shown) continue;
		std::string line = std::string("  ") + o.shown;
		// Mutant let through: no name ends on the column
		const size_t n = line.size();
		const size_t pad = n < kColumn ? kColumn - n : 1; // mull-ignore: cxx_lt_to_le
		line.append(pad, ' ');
		const std::string text = o.help + OptionList(o.name);
		for (char c : text)
		{
			line += c;
			if (c == '\n') line.append(kColumn, ' ');
		}
		out += line + '\n';
	}
	return out;
}

void PrintUsage(const char *progname, FILE *out)
{
	fprintf(
		out,
		"Usage: %s [options] [disk1.img] [disk2.img] ...\n"
		"\n"
		"Options (a value may also follow as the next argument):\n"
		"%s"
		"\n"
		"Exit status: 0 success, 1 script failed, 2 bad option, .mac file or script command,\n"
		"  3 start-up failed (ROM, disk, network), 4 a script wait timed out,\n"
		"  5 an option ended the run before the script did.\n"
		"  A script's own `exit N` sets the status to N.\n"
		"\n"
		"Without --rom, <MODEL>.ROM (e.g. MacSE.ROM) is looked for in the current directory, then\n"
		"--romdir, data/roms/ (under the current directory, MAXIVMAC_ROOT or beside the program)\n"
		"and roms/.\n"
		"\n"
		"Examples:\n"
		"  %s --model=MacII system7.img\n"
		"  %s --model=MacPlus disk.img\n",
		progname, OptionHelp().c_str(), progname, progname);
}

/* Why a command line is refused; no text: it is not. */
struct Refusal
{
	std::string what;
	bool withUsage = false; // an unknown option: the list of the known ones helps
};

[[noreturn]] static void BadUsage(const Refusal &r, const char *progname)
{
	std::fprintf(stderr, "Error: %s\n", r.what.c_str());
	if (r.withUsage)
	{
		std::fprintf(stderr, "\n");
		PrintUsage(progname);
	}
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
		if (const char *missing = ethKindMissing(findEthKind(spec.kind)->kind); *missing)
			return missing;
	}
	std::array<uint8_t, 6> mac;
	if (!lc.ethMac.empty() && !parseMac(lc.ethMac, mac))
		return "bad --eth-mac '" + lc.ethMac + "' (need a unicast xx:xx:xx:xx:xx:xx)";
	uint64_t units = 0; // mull-ignore: cxx_init_const, only there to be written to
	if (!lc.ethLatency.empty() && !parseEthLatency(lc.ethLatency, 1'000'000, units, err))
		return err;
	for (const auto &r : lc.netRedirs)
	{
		HostFwdSpec f;
		if (!parseNetRedir(r, f))
			return "bad --net-redir '" + r + "' (expected tcp:[HOSTIP:]HOSTPORT:GUESTIP:GUESTPORT)";
	}
	/* only libslirp forwards: without it the port would never listen */
	if (!lc.netRedirs.empty() && *ethKindMissing(EthKind::Slirp))
		return "--net-redir: a port forward needs libslirp, which this build does not have";
	return {};
}

static std::string CheckPortValues(const LaunchConfig &lc)
{
	for (const std::string *mode : {&lc.serialA, &lc.serialB})
	{
		if (mode->empty()) continue;
		const SerialMode *def = FindSerialMode(*mode);
		if (!def) return "unknown serial mode '" + *mode + "' (" + SerialModeForms() + ")";
		if (const char *missing = SerialModeMissing(def->kind); *missing)
			return std::string("--serial: ") + missing;
		std::string tx, rx, err;
		if (def->kind == SerialKind::File &&
			!ParseSerialFileSpec(std::string_view(*mode).substr(def->name.size()), tx, rx, err))
			return err;
	}
	size_t id = 0;
	for (const std::string &target : lc.scsiTargets)
	{
		ScsiSpec spec;
		std::string err;
		if (!ParseScsiSpec(target, spec, err)) return "--scsi" + std::to_string(id) + ": " + err;
		++id;
	}
	return {};
}

/* A size the model does not boot with would run as some other size. */
static std::string CheckRamSize(const LaunchConfig &lc)
{
	const auto &sizes = kRamSizes[static_cast<size_t>(lc.model)];
	if (lc.ramMB == 0 || sizes.has(lc.ramMB)) return {};
	return "--ram=" + std::to_string(lc.ramMB) + "M: the " + ModelToString(lc.model) +
		   " does not have that size (" + RamSizeList(sizes) + ")";
}

/* The network options only act through an adapter or a serial line. */
static std::string CheckNetworkUse(const LaunchConfig &lc)
{
	const bool adapter =
		std::any_of(lc.scsiTargets.begin(), lc.scsiTargets.end(),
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
	return {};
}

/* Options that only act through something else: refused without it. */
static std::string CheckDependencies(const LaunchConfig &lc)
{
	std::string err = CheckNetworkUse(lc);
	if (err.empty()) err = CheckRamSize(lc);
	if (!err.empty()) return err;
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

/* A .mac file names the model, and takes its ROM from data/roms. */
static std::string CheckMacFileCombination(const LaunchConfig &lc)
{
	if (lc.macFilePath.empty()) return {};
	if (lc.modelExplicit)
		return "--model cannot be used with a .mac file (the file names the model)";
	if (!lc.romDir.empty()) return "--romdir cannot be used with a .mac file (give --rom=PATH)";
	return {};
}

// The checks and notes that need the whole command line.
static std::string FinishLaunchConfig(LaunchConfig &lc)
{
	/* What one option needs from another can only be judged once a .mac file
	   has had its say: see SetLaunchConfig() */
	std::string err = CheckMacFileCombination(lc);
	if (err.empty()) err = CheckEthValues(lc);
	if (err.empty()) err = CheckPortValues(lc);
	if (err.empty() && lc.modelExplicit)
		err = CheckDependencies(lc); // never set beside a .mac file
	lc.romOnCommandLine = !lc.romPath.empty();
	lc.deviceOnCommandLine = !lc.eth.empty() || !lc.netRedirs.empty() || !lc.serialA.empty() ||
							 !lc.serialB.empty() ||
							 std::any_of(lc.scsiTargets.begin(), lc.scsiTargets.end(),
										 [](const std::string &t) { return !t.empty(); });
	return err;
}

/* One "--name", "--name=value" or "--name value" argument. */
static Refusal ParseOption(LaunchConfig &lc, int argc, char *argv[], int &i,
						   std::set<std::string> &seen)
{
	const std::string_view text = argv[i];
	const size_t eq = text.find('=');
	const std::string name = text == "-h" ? "--help" : std::string(text.substr(0, eq));
	const LaunchOption *opt = FindLaunchOption(name);
	if (!opt) return {"unknown option '" + std::string(text) + "'", true};

	std::string value;
	if (eq != std::string_view::npos)
	{
		if (opt->kind == OptionKind::Flag) return {name + " takes no value"};
		value = text.substr(eq + 1);
		if (value.empty()) return {name + " needs a value"};
	}
	else if (opt->kind == OptionKind::Once || opt->kind == OptionKind::Repeated)
	{
		if (i + 1 < argc && argv[i + 1][0] != '-') value = argv[++i];
		if (value.empty()) return {name + " needs a value"};
	}

	const bool once = opt->kind == OptionKind::Once || opt->kind == OptionKind::OptionalValue;
	if (once && !seen.insert(name).second) return {name + " is given twice"};
	std::string err;
	if (!opt->set(lc, value, err)) return {name + ": " + err};
	return {};
}

static std::string CheckTraceOptions(const LaunchConfig &lc)
{
	if (!lc.tracePath.empty() && !lc.traceCpuPath.empty())
		return "--trace and --trace-cpu cannot be used together";
	if (lc.recordPath.empty() && lc.verifyPath.empty() && lc.tracePath.empty() &&
		lc.traceCpuPath.empty() && (lc.snapshotInterval || lc.maxInstructions))
		return "--snapshot-interval and --max-instructions need --record, --verify or --trace";
	return {};
}

// Options that are each fine alone and not together.
static std::string CheckOptionsAgree(const LaunchConfig &lc)
{
	if (lc.debugger && !lc.debugServerPath.empty())
		return "--debugger and --debugserver are mutually exclusive";
	if (!lc.recordPath.empty() && !lc.verifyPath.empty())
		return "--record and --verify cannot be used together";
	if (!lc.verifyPath.empty() && lc.speed >= 0)
		return "--speed cannot be used with --verify (the golden file gives it)";
	if ((lc.logStart != 0) && lc.logCount == 0) return "--log-start needs --log-count";
	return CheckTraceOptions(lc);
}

/* Arguments that are not options are disk images, or one .mac file. */
static Refusal ReadArguments(LaunchConfig &lc, int argc, char *argv[])
{
	std::set<std::string> seen; // options that may be given only once

	for (int i = 1; i < argc; ++i)
	{
		const std::string_view arg = argv[i];
		if (arg.starts_with("-"))
		{
			const Refusal r = ParseOption(lc, argc, argv, i, seen);
			if (!r.what.empty()) return r;
		}
		else if (arg.ends_with(".mac")) // direct launch
		{
			if (!lc.macFilePath.empty()) return {"only one .mac file can be given"};
			lc.macFilePath = arg;
		}
		else if (arg.empty())
			return {"an empty argument is not a disk image"};
		else
			lc.diskPaths.emplace_back(arg);
	}

	std::string err = CheckOptionsAgree(lc);
	if (!err.empty()) return {err};

	/* --dbg-script implies --debugger (unless --debugserver is active) */
	if (!lc.dbgScripts.empty() && !lc.debugger && lc.debugServerPath.empty()) lc.debugger = true;

	return {FinishLaunchConfig(lc)};
}

/* Parse all command-line arguments into a LaunchConfig; a refused line ends the
   program with exit status 2. */
LaunchConfig ParseCommandLine(int argc, char *argv[])
{
	LaunchConfig lc;
	const Refusal r = ReadArguments(lc, argc, argv);
	// Mutant let through: without a [[noreturn]] call the compiler has no code to lose
	if (!r.what.empty()) BadUsage(r, argv[0]); // mull-ignore: cxx_remove_void_call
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
	// Mutant let through: only a sanitizer sees one past the end
	for (size_t i = 0; i < lc.scsiTargets.size(); ++i) // mull-ignore: cxx_lt_to_le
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
