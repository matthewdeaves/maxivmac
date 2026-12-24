/*
	exit_status.h — Process exit statuses

	Test scripts read these.  Documented in docs/features/SCRIPTING.md and
	PrintUsage(); keep the three in step.  A script's own `exit N` overrides
	them.
*/
#pragma once

enum : int
{
	kExitOk = 0,
	kExitScriptFailed = 1,	/* fail, expect, or a script that could not finish */
	kExitBadUsage = 2,		/* a command line or script command written wrongly */
	kExitStartupFailed = 3, /* something asked for at start is not there */
	kExitTimeout = 4,		/* a `wait` ran out of time */
};

/* Set when something the command line asked for could not be provided.  The
   shell checks it before the first script line runs and gives up. */
inline bool g_startupFailed = false;
