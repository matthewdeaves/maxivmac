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
			fprintf(stderr, "Error: --headless needs --model=MODEL (e.g. --model=MacPlus) or a .mac file\n");
			ProgramCleanup();
			return kExitBadUsage;
		}
		/* Headless: parse .mac file if provided, then boot directly */
		if (!lc.macFilePath.empty())
		{
			MacFileEntry entry;
			std::string err;
			if (!ParseMacFile(lc.macFilePath, entry, err))
			{
				fprintf(stderr, "Error: %s\n", err.c_str());
				ProgramCleanup();
				// a file that is there but cannot be read is a mistake in it
				return std::filesystem::exists(lc.macFilePath) ? kExitBadUsage : kExitStartupFailed;
			}
			std::string dataDir = ResolveDataDir("");
			ValidateMacEntry(entry, dataDir);
			if (!entry.romAvailable && lc.romPath.empty())
			{
				fprintf(stderr, "%s: %s\n", lc.macFilePath.c_str(), entry.validationError.c_str());
				ProgramCleanup();
				return kExitStartupFailed;
			}
			LaunchConfig macLc = LaunchConfigFromMacEntry(entry, dataDir);
			SetLaunchConfig(macLc);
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
		MacFileEntry entry;
		std::string err;
		if (!ParseMacFile(lc.macFilePath, entry, err))
		{
			fprintf(stderr, "Error: %s\n", err.c_str());
			ProgramCleanup();
			return std::filesystem::exists(lc.macFilePath) ? kExitBadUsage : kExitStartupFailed;
		}
		std::string dataDir = ResolveDataDir("");
		ValidateMacEntry(entry, dataDir);
		if (!entry.romAvailable && lc.romPath.empty())
		{
			fprintf(stderr, "%s: %s\n", lc.macFilePath.c_str(), entry.validationError.c_str());
			ProgramCleanup();
			return kExitStartupFailed;
		}
		LaunchConfig macLc = LaunchConfigFromMacEntry(entry, dataDir);
		SetLaunchConfig(macLc);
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
	const Debugger *dbg = Debugger::instance();
	const bool unfinished = dbg && dbg->scriptUnfinished();

	shell.shutdown();
	ProgramCleanup();
	if (unfinished)
	{
		fprintf(stderr, "FAIL: script did not finish: the emulated Mac stopped first\n");
		return kExitScriptFailed;
	}
	return kExitOk;
}
