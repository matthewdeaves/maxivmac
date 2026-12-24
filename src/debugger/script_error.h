/*
	script_error.h — A command that did not do what it was asked

	Both print the message (printf style; a newline is added).  Typed at the
	prompt, that is all they do.  In unattended script mode (--dbg-script
	without --debugger) a script must not carry on and report success, so they
	also name the script file, line and command, and end the run.
*/
#pragma once

class Debugger;

/* The command is written wrongly or cannot be understood (kExitBadUsage). */
void ScriptError(Debugger &dbg, const char *fmt, ...);

/* The command is fine but what it asked for did not happen
   (kExitScriptFailed). */
void ScriptFailure(Debugger &dbg, const char *fmt, ...);
