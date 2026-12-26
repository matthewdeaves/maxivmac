/*
	app_main.cpp — unified entry point

	Selects ImGui or Headless backend at runtime based on --headless
	flag (or --verify, which implies headless).
*/

#include <filesystem>
#include "platform/imgui_backend.h"
#include "core/exit_status.h"
#include "platform/headless_backend.h"
#include "platform/emulator_shell.h"
#include "config/mac_file.h"
#include "core/config_loader.h"
#include "core/main.h"
#include "debugger/debugger.h"

/* Reads the .mac file named on the command line into the launch settings.
   Says why not and returns the exit status on failure. */
static int LoadMacLaunch(const LaunchConfig &lc)
{
	MacFileEntry entry;
	std::string err;
	if (!ParseMacFile(lc.macFilePath, entry, err))
	{
		fprintf(stderr, "Error: %s\n", err.c_str());
		// a file that is there but cannot be read is a mistake in it
		std::error_code ec; // a name the system refuses must not throw here
		return std::filesystem::exists(lc.macFilePath, ec) ? kExitBadUsage : kExitStartupFailed;
	}
	std::string dataDir = ResolveDataDir("");
	ValidateMacEntry(entry, dataDir);
	if (!entry.romAvailable && lc.romPath.empty())
	{
		fprintf(stderr, "%s: %s\n", lc.macFilePath.c_str(), entry.validationError.c_str());
		return kExitStartupFailed;
	}
	SetLaunchConfig(LaunchConfigFromMacEntry(entry, dataDir));
	return kExitOk;
}

static bool ReportUnfinishedScript()
{
	Debugger *dbg = Debugger::instance();
	if (!dbg || !dbg->scriptUnfinished()) return false;
	dbg->printUnfinished("the emulated Mac stopped first");
	return true;
}

int main(int argc, char **argv)
{
	ProgramEarlyInit(argc, argv);
	const LaunchConfig &lc = GetLaunchConfig();
	if (lc.help) return 0;

	/* Pick backend based on runtime flags */
	ImGuiBackend imguiBackend;
	HeadlessBackend headlessBackend;
	PlatformBackend &backend = lc.headless ? static_cast<PlatformBackend &>(headlessBackend)
										   : static_cast<PlatformBackend &>(imguiBackend);

	EmulatorShell shell(&backend);

	if (lc.headless)
	{
		/* Without --model (or a .mac file / --verify) machine creation is left
		   to the model selector, which a headless run does not have; carrying
		   on dereferenced a null machine. */
		if (lc.macFilePath.empty() && !lc.modelExplicit)
		{
			fprintf(
				stderr,
				"Error: --headless needs --model=MODEL (e.g. --model=MacPlus) or a .mac file\n");
			ProgramCleanup();
			return kExitBadUsage;
		}
		/* Headless: parse .mac file if provided, then boot directly */
		if (!lc.macFilePath.empty())
		{
			const int failed = LoadMacLaunch(lc);
			if (failed != kExitOk)
			{
				ProgramCleanup();
				return failed;
			}
		}
		if (!shell.init(argc, argv))
		{
			shell.shutdown();
			ProgramCleanup();
			return kExitStartupFailed;
		}
	}
	else if (lc.modelExplicit)
	{
		/* ImGui with --model: full init, boot directly */
		if (!shell.init(argc, argv))
		{
			shell.shutdown();
			ProgramCleanup();
			return kExitStartupFailed;
		}
		imguiBackend.setUIState(UIState::Windowed);
	}
	else if (!lc.macFilePath.empty())
	{
		/* Direct .mac file launch — parse, validate, boot */
		const int failed = LoadMacLaunch(lc);
		if (failed != kExitOk)
		{
			ProgramCleanup();
			return failed;
		}
		if (!shell.init(argc, argv))
		{
			shell.shutdown();
			ProgramCleanup();
			return kExitStartupFailed;
		}
		imguiBackend.setUIState(UIState::Windowed);
	}
	else
	{
		/* ImGui without --model: platform init only, show Launcher */
		if (!shell.initPlatform(argc, argv))
		{
			shell.shutdown();
			ProgramCleanup();
			return kExitStartupFailed;
		}

		std::string dataDir = ResolveDataDir("");
		if (dataDir.empty())
		{
			fprintf(stderr, "Error: data/ directory not found\n");
			shell.shutdown();
			ProgramCleanup();
			return kExitStartupFailed;
		}

		auto entries = ScanMacDirectory(dataDir + "/macs");
		for (auto &e : entries)
			ValidateMacEntry(e, dataDir);

		if (!imguiBackend.createLauncher(std::move(entries)))
		{
			shell.shutdown();
			ProgramCleanup();
			return kExitStartupFailed;
		}
		imguiBackend.setUIState(UIState::Launcher);
	}

	backend.runLoop();

	/* The machine stopped by itself (the guest shut down) under a script */
	const bool unfinished = ReportUnfinishedScript();

	shell.shutdown();
	ProgramCleanup();
	if (unfinished)
		return kExitScriptFailed;
	return kExitOk;
}
