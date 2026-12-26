/*
	cmd_help.cpp — Help and quit commands
*/

#include "debugger/script_error.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "core/exit_status.h"

#include <cstdio>
#include <cstdlib>
#include <string_view>

void CmdHelp(Debugger &dbg, const std::vector<Token> &args)
{
	if (!args.empty() && !args[0].isEnd())
	{
		if (!NoMoreArgs(dbg, args, 1)) return;
		/* Detailed help for a specific command */
		auto *table = dbg.commandTable();
		int n = dbg.commandTableSize();
		auto *entry = DispatchCommand(args[0].text, table, n);
		if (entry)
		{
			dbg.io().write("%.*s", static_cast<int>(entry->helpFull.size()),
						   entry->helpFull.data());
			return;
		}
		ScriptError(dbg, "No help for '%s'", args[0].text.c_str());
		return;
	}

	/* Auto-generated help grouped by category */
	dbg.io().write("maxivmac debugger commands:\n\n");

	static constexpr std::string_view categories[] = {
		"Execution", "Breakpoints", "Memory", "Tracing",
		"Information", "Scripting", "Guest", "Other"
	};

	auto *table = dbg.commandTable();
	int n = dbg.commandTableSize();

	for (auto cat : categories)
	{
		bool headerShown = false;
		for (int i = 0; i < n; ++i)
		{
			auto &cmd = table[i];
			if (cmd.category != cat) continue;
			if (!headerShown)
			{
				dbg.io().write("%.*s:\n", static_cast<int>(cat.size()), cat.data());
				headerShown = true;
			}
			if (cmd.shortcut.empty())
				dbg.io().write("  %-14.*s %.*s\n",
							   static_cast<int>(cmd.name.size()), cmd.name.data(),
							   static_cast<int>(cmd.helpBrief.size()), cmd.helpBrief.data());
			else
				dbg.io().write("  %-14.*s %.*s\n",
							   // Format: "name (shortcut)"
							   static_cast<int>(cmd.name.size() + 3 + cmd.shortcut.size()),
							   (std::string(cmd.name) + " (" + std::string(cmd.shortcut) + ")").c_str(),
							   static_cast<int>(cmd.helpBrief.size()), cmd.helpBrief.data());
		}
		if (headerShown) dbg.io().write("\n");
	}

	dbg.io().write("Empty line repeats last command. 'help <cmd>' for details.\n");
}

void CmdQuit(Debugger &dbg, const std::vector<Token> &args)
{
	if (!NoMoreArgs(dbg, args, 0)) return;
	dbg.io().write("Quitting.\n");
	EndRun(kExitOk);
}

/* exit [status]: what a shell can pass on is 0 to 255. */
void CmdExit(Debugger &dbg, const std::vector<Token> &args)
{
	int code = 0;
	if (!args.empty() && !args[0].isEnd())
	{
		if (!args[0].isNumber() || args[0].numValue > 255)
		{
			ScriptError(dbg, "Usage: exit [status]   (0 to 255)");
			return;
		}
		if (!NoMoreArgs(dbg, args, 1)) return;
		code = static_cast<int>(args[0].numValue);
	}

	dbg.io().write("Exiting with code %d\n", code);
	EndRun(code);
}
