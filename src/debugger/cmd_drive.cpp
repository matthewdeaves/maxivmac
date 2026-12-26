/*
	cmd_drive.cpp — Debugger command: mount/unmount/list shared drives
*/

#include "debugger/script_error.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "core/extn_extfs.h"

#include <cstdlib>

void CmdDrive(Debugger &dbg, const std::vector<Token> &args)
{
	auto &io = dbg.io();

	if (args.empty())
	{
		ScriptError(dbg, "usage: drive mount <path> | unmount <slot> | list");
		return;
	}

	if (args[0].text == "mount" && args.size() >= 2 && !args[1].text.empty())
	{
		/* An unquoted path is split at each '/', and would mount the wrong one */
		if (!NoMoreArgs(dbg, args, 2)) return;
		int slot = ExtFSMountDrive(args[1].text);
		if (slot < 0)
			ScriptFailure(dbg, "mount failed: path invalid or no free slot: %s",
						  args[1].text.c_str());
		else
			io.write("mounted slot %d\n", slot);
	}
	else if (args[0].text == "unmount" && args.size() >= 2)
	{
		if (!NoMoreArgs(dbg, args, 2)) return;
		if (!args[1].isNumber() || args[1].numValue > 255)
		{
			ScriptError(dbg, "usage: drive unmount <slot number>");
			return;
		}
		int slot = static_cast<int>(args[1].numValue);
		if (!ExtFSUnmountDrive(slot))
			ScriptFailure(dbg, "slot %d is not mounted", slot);
		else
			io.write("unmounted slot %d\n", slot);
	}
	else if (args[0].text == "list")
	{
		if (!NoMoreArgs(dbg, args, 1)) return;
		auto printLine = [](void *ctx, const char *line)
		{ static_cast<DbgIO *>(ctx)->write("%s\n", line); };
		ExtFSDriveList(printLine, &io);
	}
	else
	{
		ScriptError(dbg, "usage: drive mount <path> | unmount <slot> | list");
	}
}
