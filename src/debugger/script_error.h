/*
	script_error.h — A command that did not do what it was asked

	Both print the message (printf style; a newline is added).  Typed at the
	prompt, that is all they do.  In unattended script mode (--dbg-script
	without --debugger) a script must not carry on and report success, so they
	also name the script file, line and command, and end the run.
*/
#pragma once

#include "debugger/dbg_io.h"

#include <cstddef>
#include <vector>

class Debugger;
struct Token;

/* The command is written wrongly or cannot be understood (kExitBadUsage). */
void ScriptError(Debugger &dbg, const char *fmt, ...) DBG_PRINTF(2, 3);

/* The command is fine but what it asked for did not happen
   (kExitScriptFailed). */
void ScriptFailure(Debugger &dbg, const char *fmt, ...) DBG_PRINTF(2, 3);

/* True when nothing follows args[idx - 1]; otherwise a ScriptError naming the
   word the command has no use for. */
bool NoMoreArgs(Debugger &dbg, const std::vector<Token> &args, size_t idx);

/* The token's 32-bit number in `out`; otherwise a ScriptError naming it. */
bool NumberArg(Debugger &dbg, const Token &t, uint32_t &out);
