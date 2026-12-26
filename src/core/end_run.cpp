// SPDX-License-Identifier: GPL-2.0-only
// Part of maxivmac (GPL v2, see LICENSE).

#include "core/exit_status.h"
#include "debugger/debugger.h"

#include <cstdlib>
#include <string>

void EndRun(int status, const char *cutBy)
{
	Debugger *dbg = Debugger::instance();
	// A script that has ended has exited: in script mode a cut always finds one.
	if (cutBy && status == kExitOk && dbg && (dbg->scriptMode() || dbg->scriptUnfinished()))
	{
		const std::string why = std::string(cutBy) + " ended the run before the script did";
		dbg->printUnfinished(why.c_str());
		std::exit(kExitCutShort);
	}
	std::exit(status);
}
