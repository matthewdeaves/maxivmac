/*
	config_loader.h

	Command-line argument parsing for runtime model/g_rom/g_ram/screen
	configuration. Part of Phase 5 multi-model support.
*/

#pragma once

#include "core/machine_config.h"
#include "core/emulator_config.h"
#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct LaunchConfig
{
	MacModel model = MacModel::II;
	bool modelExplicit = false; // true only if --model was passed
	std::string unknownModel;	// a model name nothing matches
	std::string romPath;
	std::vector<std::string> diskPaths;
	uint32_t ramMB = 0;	  // 0 = use model default
	uint16_t screenW = 0; // 0 = use model default
	uint16_t screenH = 0;
	static constexpr uint8_t kScreenDepthDefault = 0xFF; // sentinel: use model default
	uint8_t screenDepth = kScreenDepthDefault;			 // log2 bpp, or 0xFF = not specified
	int speed = -1;										 // -1 = model default
	int scale = 0;										 // 0 = use default (2)
	uint32_t logStart = 0; // first instruction to log (0 = no logging)
	uint32_t logCount = 0; // how many instructions to log (0 = no logging)
	bool fullscreen = false;
	bool headless = false;
	bool silent = false;
	bool traceTraps = false;
	bool reportOddAccess = false; // --report-odd-access: accesses a 68000 would fault on
	bool help = false;
	std::string title;	 // --title: window title (platform-specific)
	std::string romDir;	 // --romdir: directory to search for ROM files
	std::string dataDir; // resolved data/ directory (set by ResolveDataDir)

	// StateRecorder options
	std::string recordPath;		   // --record=<path>
	std::string verifyPath;		   // --verify=<path>
	std::string tracePath;		   // --trace=<path> (CPU+IO text)
	std::string traceCpuPath;	   // --trace-cpu=<path> (CPU-only text)
	uint32_t snapshotInterval = 0; // --snapshot-interval=N (0=default 100K)
	uint64_t maxInstructions = 0;  // --max-instructions=N (0=default 20M)

	// Serial port backends
	std::string serialA; // --serial-a=MODE (modem port, SCC channel A)
	std::string serialB; // --serial-b=MODE (printer port, SCC channel B)

	// Networking: host port forwards for any slirp backend (SLIP serial or --eth=slirp)
	std::vector<std::string> netRedirs; // --net-redir=tcp:hostport:guestip:guestport (alias --slip-redir)

	// SCSI targets and Ethernet
	std::array<std::string, 7> scsiTargets; // --scsiN=daynaport|none (N = SCSI ID 0..6)
	std::string eth;						// --eth=slirp[,hostfwd=tcp::HOSTPORT-GUESTIP:GUESTPORT]
	std::string ethMac;						// --eth-mac=xx:xx:xx:xx:xx:xx
	std::string ethLatency;					// --eth-latency=10ms (emulated time; "" = default, 0 = off)

	bool diskSnapshot = false; // --disk-snapshot: guest writes go to a throw-away copy of each image

	// Shared drives
	std::vector<std::string> sharedDirs; // --shared <path> (repeatable)

	// Debugger
	bool debugger = false;
	bool explicitDebugger = false; // true if --debugger was given explicitly
	std::string debugServerPath;		 // empty = not enabled, "auto" = default path
	std::vector<std::string> dbgScripts; // --dbg-script=FILE (repeatable)
	std::string diagSubsystems;			 // --diag=extfs,guest,...

	// Direct .mac file launch (positional arg ending in .mac)
	std::string macFilePath;

	// What the command line itself named, as opposed to a .mac file or a default:
	// if it cannot be had, even an interactive session stops.
	bool romOnCommandLine = false;
	bool deviceOnCommandLine = false; // --eth, --net-redir, --serial-a/b, --scsiN

	// Nobody is at the keyboard (headless or scripted, and no debugger front end):
	// anything asked for and not got is then a start-up failure.
	bool unattended() const
	{
		return !explicitDebugger && debugServerPath.empty() && (headless || !dbgScripts.empty());
	}
};

// How an option takes its value.
enum class OptionKind
{
	Flag,		  // no value
	Once,		  // one value, given once
	Repeated,	  // one value each time: a list
	OptionalValue // alone, or "--name=value"; once
};

// A row of the option table (config_loader.cpp).
struct LaunchOption
{
	const char *name;	// "--model"
	const char *macKey; // the key in a .mac file, or nullptr
	OptionKind kind;
	bool (*set)(LaunchConfig &lc, const std::string &value, std::string &err);
	const char *shown; // how --help writes it, or nullptr if not listed
	const char *help;
};

std::span<const LaunchOption> LaunchOptions();
const LaunchOption *FindLaunchOption(std::string_view name); // nullptr if none

// Parse command-line arguments into a LaunchConfig.
LaunchConfig ParseCommandLine(int argc, char *argv[]);

// Why what was asked for cannot all be done, or "" (also for one option
// needing another).  Call it on the command line and a .mac file merged.
std::string CheckLaunchConfig(const LaunchConfig &lc);

// What a .mac file (or the launcher) chose, under the command line: whatever
// the command line names wins, and its disks and shared folders are added.
LaunchConfig MergeLaunchConfig(const LaunchConfig &commandLine, const LaunchConfig &entry);

// Convert LaunchConfig → MachineConfig (applies overrides on top of model defaults).
MachineConfig BuildMachineConfig(const LaunchConfig &launch);

// Convert LaunchConfig → EmulatorConfig (presentation/UX settings).
EmulatorConfig BuildEmulatorConfig(const LaunchConfig &launch);

// Print usage/help to stderr.
void PrintUsage(const char *progname);

// Parse a model name string (case-insensitive) to MacModel enum.
// Returns true on success.
bool ParseModelName(const std::string &name, MacModel &out);

// Return the canonical string name for a model (e.g. "MacPlus").
// This is also the ROM base name: DefaultRomFileName = ModelToString + ".ROM".
const char *ModelToString(MacModel model);

// Return the default ROM filename for a model (e.g. "MacPlus.ROM").
const char *DefaultRomFileName(MacModel model);

// Resolve ROM path: if romPath is set, return it; otherwise search
// CWD, romDir (if non-empty), and CWD/roms/ for the model's default ROM filename.
// Returns empty string if not found.
std::string ResolveRomPath(const std::string &romPath, MacModel model,
						   const std::string &romDir = {});

// Forward declaration
struct MacFileEntry;

// Convert a parsed .mac file entry into a LaunchConfig.
LaunchConfig LaunchConfigFromMacEntry(const MacFileEntry &entry, std::string_view dataDir);
