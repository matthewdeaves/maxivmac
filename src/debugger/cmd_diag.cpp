/*
	cmd_diag.cpp — Debugger command: diag subsystem on/off
*/

#include "core/diag.h"
#include "debugger/script_error.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"

/* The on|off that is args[1], and the last word. */
static bool ParseOnOff(Debugger &dbg, const std::vector<Token> &args, bool &on)
{
	if (args[1].text != "on" && args[1].text != "off")
	{
		ScriptError(dbg, "Error: expected on or off, not '%s'", args[1].text.c_str());
		return false;
	}
	on = args[1].text == "on";
	return NoMoreArgs(dbg, args, 2);
}

static void ReportUnknownSubsystem(Debugger &dbg, const std::vector<Token> &args)
{
	std::string known;
	for (size_t i = 0; i < DiagConfig::count(); ++i)
		known += std::string(" ") + DiagConfig::tag(static_cast<DiagSubsystem>(i));
	// the tokenizer splits at '-': name what was written, not its first part
	std::string written = args[0].text;
	for (size_t i = 1; i < args.size() && args[i].glued && !args[i].isEnd(); ++i)
		written += args[i].text;
	ScriptError(dbg, "Unknown subsystem '%s'. Known:%s", written.c_str(), known.c_str());
}

static void DiagAll(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.size() < 2 || args[1].isEnd())
	{
		ScriptError(dbg, "Usage: diag all <on|off>");
		return;
	}
	bool on = false;
	if (!ParseOnOff(dbg, args, on)) return;
	Diag().setAll(on);
	dbg.io().write("All diagnostics %s\n", on ? "enabled" : "disabled");
}

void CmdDiag(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		/* No arguments: list all subsystems and their state */
		for (size_t i = 0; i < DiagConfig::count(); ++i)
		{
			auto s = static_cast<DiagSubsystem>(i);
			dbg.io().write("  %-10s %s\n", DiagConfig::tag(s), Diag().isEnabled(s) ? "on" : "off");
		}
		return;
	}

	auto &target = args[0].text;

	if (target == "all")
	{
		DiagAll(dbg, args);
		return;
	}

	DiagSubsystem s;
	if (!DiagConfig::fromName(target.c_str(), s))
	{
		ReportUnknownSubsystem(dbg, args);
		return;
	}

	if (args.size() < 2 || args[1].isEnd())
	{
		dbg.io().write("%s is %s\n", DiagConfig::tag(s), Diag().isEnabled(s) ? "on" : "off");
		return;
	}

	bool on = false;
	if (!ParseOnOff(dbg, args, on)) return;
	Diag().set(s, on);
	dbg.io().write("%s %s\n", DiagConfig::tag(s), on ? "enabled" : "disabled");
}
