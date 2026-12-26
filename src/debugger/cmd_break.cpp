/*
	cmd_break.cpp — Breakpoint and watchpoint commands
*/

#include "debugger/script_error.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "debugger/symbols.h"
#include "debugger/settings.h"
#include "debugger/bp_text.h"
#include "debugger/bp_screen.h"
#include "debugger/script_paths.h"
#include "debugger/cmd_script.h"

#include "core/machine.h"
#include "core/ict_scheduler.h"
#include "cpu/trap_counter.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

/* The watchpoint operator written as `op`, or -1 when there is none such. */
static int ValCondOp(const std::string &op)
{
	static const char *const kOps[] = {"==", "!=", "<", ">", "<=", ">=", "&"};
	for (int i = 0; i < 7; ++i)
		if (op == kOps[i]) return i;
	return -1;
}

/* Parse a watchpoint value condition: "if val <op> <value>" */
static bool ParseValCond(Debugger &dbg, const std::vector<Token> &args, int startIdx,
						 bool &hasValCond, uint8_t &valCondOp, uint32_t &valCondValue)
{
	hasValCond = false;
	valCondOp = 0;
	valCondValue = 0;

	/* Look for "if" "val" <op> <value> */
	int i = startIdx;
	auto end = static_cast<int>(args.size());
	while (i < end && !args[i].isEnd())
	{
		if (args[i].isWord("if"))
		{
			++i;
			if (i < end && args[i].isWord("val"))
			{
				++i;
				if (i < end && args[i].isOperator())
				{
					const int code = ValCondOp(args[i].text);
					if (code < 0)
					{
						ScriptError(dbg, "Unknown watchpoint operator '%s'", args[i].text.c_str());
						return false;
					}
					valCondOp = static_cast<uint8_t>(code);
					++i;
					if (i < end && args[i].isNumber())
					{
						if (!NumberArg(dbg, args[i], valCondValue)) return false;
						hasValCond = true;
						return NoMoreArgs(dbg, args, i + 1);
					}
					ScriptError(dbg, "Expected value after operator");
					return false;
				}
			}
			ScriptError(dbg, "Expected 'val <op> <value>' after 'if'");
			return false;
		}
		return NoMoreArgs(dbg, args, i);
	}
	return true;
}

/* Returns true if it added a breakpoint to the list. */
/* break text "pattern" — text breakpoint */
static bool AddTextBreak(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.size() < 2 || args[1].isEnd() || args[1].text.empty())
	{
		ScriptError(dbg, "Usage: break text \"pattern\"");
		return false;
	}
	if (!NoMoreArgs(dbg, args, 2)) return false;
	Debugger::Breakpoint bp;
	bp.enabled = true;
	bp.kind = Debugger::Breakpoint::Kind::Text;
	bp.textPattern = args[1].text;
	uint32_t id = dbg.addBreakpoint(std::move(bp));
	dbg.io().write("Breakpoint %u: text \"%s\"\n", id,
				   dbg.breakpoints().back().textPattern.c_str());
	return true;
}

/* break off — power-off breakpoint */
static bool AddPowerOffBreak(Debugger &dbg, const std::vector<Token> &args)
{
	if (!NoMoreArgs(dbg, args, 1)) return false;
	Debugger::Breakpoint bp;
	bp.enabled = true;
	bp.kind = Debugger::Breakpoint::Kind::PowerOff;
	uint32_t id = dbg.addBreakpoint(std::move(bp));
	dbg.io().write("Breakpoint %u: power-off\n", id);
	return true;
}

/* break screen "ref.png" [threshold%] — screen breakpoint */
static bool AddScreenBreak(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.size() < 2 || args[1].isEnd())
	{
		ScriptError(dbg, "Usage: break screen \"ref.png\" [threshold%%]");
		return false;
	}
	Debugger::Breakpoint bp;
	bp.enabled = true;
	bp.kind = Debugger::Breakpoint::Kind::Screen;
	if (!bp.screenMatcher.loadReference(args[1].text))
	{
		ScriptError(dbg, "Error: cannot load reference PNG '%s'", args[1].text.c_str());
		return false;
	}
	size_t idx = 2;
	if (idx < args.size() && !args[idx].isEnd() &&
		!ParseScreenPercent(dbg, args, idx, bp.screenMatcher))
		return false;
	if (!NoMoreArgs(dbg, args, idx)) return false;
	uint32_t id = dbg.addBreakpoint(std::move(bp));
	dbg.io().write("Breakpoint %u: screen \"%s\" (threshold %.1f%%)\n", id,
				   args[1].text.c_str(), dbg.breakpoints().back().screenMatcher.threshold);
	return true;
}

/* break #N or break #-N — instruction-count breakpoint */
static bool AddInsnBreak(Debugger &dbg, const std::vector<Token> &args)
{
	bool negative = false;
	size_t numIdx = 1;

	if (args[1].isOperator("-") && args.size() >= 3 && args[2].isNumber())
	{
		negative = true;
		numIdx = 2;
	}
	else if (!args[1].isNumber())
	{
		ScriptError(dbg, "Usage: break #<N> or break #-<N>");
		return false;
	}

	if (!NoMoreArgs(dbg, args, numIdx + 1)) return false;
	InstructionCount n = args[numIdx].numValue;
	if (negative)
	{
		if (n > g_instructionCount)
		{
			ScriptFailure(dbg, "Error: offset %" PRIu64 " exceeds current insn count %" PRIu64, n,
						  g_instructionCount);
			return false;
		}
		n = g_instructionCount - n;
		dbg.io().write("(resolved to instruction #%" PRIu64 ")\n", n);
	}
	uint32_t id = dbg.setInsnBreak(n);
	dbg.io().write("Breakpoint %u at instruction #%" PRIu64 "\n", id, n);
	return false;
}

/* break cycle <N> or break cycle +<N> — cycle-count breakpoint */
static bool AddCycleBreak(Debugger &dbg, const std::vector<Token> &args)
{
	ScaledCycleCount target = 0;
	if (args[1].isOperator("+") && args.size() >= 3 && args[2].isNumber())
	{
		target = g_ict.getCurrent() + std::min(args[2].numValue, kLongestScriptTime);
	}
	else if (args[1].isNumber())
	{
		target = args[1].numValue;
	}
	else
	{
		ScriptError(dbg, "Usage: break cycle <N> or break cycle +<N>");
		return false;
	}
	if (!NoMoreArgs(dbg, args, args[1].isNumber() ? 2 : 3)) return false;
	uint32_t id = dbg.setCycleBreak(target);
	dbg.io().write("Breakpoint %u at unit %" PRIu64 "\n", id, target);
	return false;
}

/* The words after "if", as written; false after reporting a bad form */
static bool ParseCondition(Debugger &dbg, const std::vector<Token> &args, std::string &condition)
{
	if (args.size() > 1 && !args[1].isEnd() &&
		(!args[1].isWord("if") || args.size() < 3 || args[2].isEnd()))
	{
		ScriptError(dbg, "Usage: break <location> [if <condition>]");
		return false;
	}
	for (size_t i = 1; i < args.size(); ++i)
	{
		if (args[i].isWord("if"))
		{
			/* Capture everything after "if" as the condition */
			for (size_t j = i + 1; j < args.size(); ++j)
			{
				if (args[j].isEnd()) break;
				if (!condition.empty() && !args[j].glued) condition += ' ';
				condition += args[j].text;
			}
			break;
		}
	}
	return true;
}

static void ReportAddressBreak(Debugger &dbg, uint32_t id, uint32_t addr, uint16_t trapWord,
							   uint16_t subtrapSelector)
{
	if (subtrapSelector != 0)
	{
		dbg.io().write("Breakpoint %u on subtrap %s ($%04X sel $%02X)\n", id,
					   SymbolsSubtrapName(trapWord, subtrapSelector), trapWord, subtrapSelector);
	}
	else if (trapWord)
	{
		dbg.io().write("Breakpoint %u on trap %s ($%04X)\n", id, SymbolsTrapName(trapWord),
					   trapWord);
	}
	else
	{
		auto sym = SymbolsAtAddress(addr);
		if (!sym.empty())
			dbg.io().write("Breakpoint %u at $%08X (%.*s)\n", id, addr,
						   static_cast<int>(sym.size()), sym.data());
		else
			dbg.io().write("Breakpoint %u at $%08X\n", id, addr);
	}
}

static bool AddBreak(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		ScriptError(dbg, "Usage: break <location> [if <cond>]\n"
						 "       break #<insn>   Break at instruction number\n"
						 "       break text \"pattern\"  Break on text match\n"
						 "       break off       Break on power-off");
		return false;
	}

	if (args[0].isWord("text")) return AddTextBreak(dbg, args);
	if (args[0].isWord("off")) return AddPowerOffBreak(dbg, args);
	if (args[0].isWord("screen")) return AddScreenBreak(dbg, args);
	if (args[0].isOperator("#") && args.size() >= 2) return AddInsnBreak(dbg, args);
	if (args[0].isWord("cycle") && args.size() >= 2) return AddCycleBreak(dbg, args);

	uint32_t addr = 0;
	uint16_t trapWord = 0;
	uint16_t subtrapSelector = 0;

	if (!args[0].isNumber() && !args[0].isWord())
	{
		ScriptError(dbg, "Expected address or symbol name");
		return false;
	}
	if (!ResolveTarget(dbg, args[0], addr, trapWord, subtrapSelector)) return false;

	std::string condition;
	if (!ParseCondition(dbg, args, condition)) return false;

	uint32_t id = dbg.addBreakpoint(addr, trapWord, subtrapSelector, condition);
	ReportAddressBreak(dbg, id, addr, trapWord, subtrapSelector);
	if (!condition.empty()) dbg.io().write("  condition: %s\n", condition.c_str());
	return true;
}

void CmdBreak(Debugger &dbg, const std::vector<Token> &args)
{
	AddBreak(dbg, args);
}

/* What a watchpoint is set on: an address, or a global, whose size becomes
   the length.  False after saying what is wrong with it. */
static bool WatchTarget(Debugger &dbg, const Token &t, uint32_t &addr, uint32_t &len)
{
	if (t.isNumber()) return NumberArg(dbg, t, addr);
	if (!t.isWord())
	{
		ScriptError(dbg, "Expected address or symbol name");
		return false;
	}
	uint16_t tw;
	if (!SymbolsResolve(t.text, addr, tw))
	{
		ScriptError(dbg, "Cannot resolve '%s'", t.text.c_str());
		return false;
	}
	/* Auto-detect size from global */
	const uint16_t sz = SymbolsSizeAt(addr);
	if (sz > 0) len = sz;
	return true;
}

static void DoWatch(Debugger &dbg, const std::vector<Token> &args, char mode)
{
	if (args.empty() || args[0].isEnd())
	{
		ScriptError(dbg, "Usage: %cwatch <addr> [len] [if val <op> <value>]",
					mode == 'R' ? 'r' : (mode == 'A' ? 'a' : ' '));
		return;
	}

	uint32_t addr = 0;
	uint32_t len = 1;
	int nextArg = 1;

	if (!WatchTarget(dbg, args[0], addr, len)) return;

	/* Optional explicit length */
	if (nextArg < static_cast<int>(args.size()) && args[nextArg].isNumber())
	{
		if (!NumberArg(dbg, args[nextArg], len)) return;
		++nextArg;
	}

	bool hasValCond;
	uint8_t valCondOp;
	uint32_t valCondValue;
	if (!ParseValCond(dbg, args, nextArg, hasValCond, valCondOp, valCondValue)) return;

	uint32_t id = dbg.addWatchpoint(addr, len, mode, hasValCond, valCondOp, valCondValue);

	const char *modeStr = (mode == 'W') ? "write" : (mode == 'R') ? "read" : "access";
	auto sym = SymbolsAtAddress(addr);
	if (!sym.empty())
		dbg.io().write("Watchpoint %u: %s $%08X-%08X (%.*s)\n", id, modeStr, addr, addr + len,
					   static_cast<int>(sym.size()), sym.data());
	else
		dbg.io().write("Watchpoint %u: %s $%08X-%08X\n", id, modeStr, addr, addr + len);
}

void CmdWatch(Debugger &dbg, const std::vector<Token> &args)
{
	DoWatch(dbg, args, 'W');
}

void CmdRwatch(Debugger &dbg, const std::vector<Token> &args)
{
	DoWatch(dbg, args, 'R');
}

void CmdAwatch(Debugger &dbg, const std::vector<Token> &args)
{
	DoWatch(dbg, args, 'A');
}

/* The id a command names; 0, which nothing has, when it is too large for one. */
static uint32_t IdOf(const Token &t)
{
	return t.numValue > UINT32_MAX ? 0 : static_cast<uint32_t>(t.numValue);
}

void CmdDelete(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		/* Delete all — check if confirmation is required */
		bool confirm = false;
		SettingGetBool("confirm", confirm);
		if (confirm)
		{
			dbg.io().write("Delete all breakpoints and watchpoints? (y/n) ");
			dbg.io().flush();
			char buf[64];
			if (!dbg.io().readLine(buf, sizeof(buf))) return;
			if (buf[0] != 'y' && buf[0] != 'Y')
			{
				dbg.io().write("Not confirmed.\n");
				return;
			}
		}

		int count = 0;
		while (!dbg.breakpoints().empty())
		{
			dbg.deleteById(dbg.breakpoints().front().id);
			++count;
		}
		while (!dbg.watchpoints().empty())
		{
			dbg.deleteById(dbg.watchpoints().front().id);
			++count;
		}
		dbg.io().write("Deleted %d breakpoints/watchpoints\n", count);
		return;
	}

	if (args[0].isNumber())
	{
		if (!NoMoreArgs(dbg, args, 1)) return;
		if (dbg.deleteById(IdOf(args[0])))
			dbg.io().write("Deleted %" PRIu64 "\n", args[0].numValue);
		else
			ScriptFailure(dbg, "No breakpoint/watchpoint with id %" PRIu64, args[0].numValue);
		return;
	}
	ScriptError(dbg, "Usage: delete [<id>]");
}

void CmdDisable(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || !args[0].isNumber())
	{
		ScriptError(dbg, "Usage: disable <id>");
		return;
	}
	if (!NoMoreArgs(dbg, args, 1)) return;
	if (dbg.enableById(IdOf(args[0]), false))
		dbg.io().write("Disabled %" PRIu64 "\n", args[0].numValue);
	else
		ScriptFailure(dbg, "No breakpoint/watchpoint with id %" PRIu64, args[0].numValue);
}

void CmdEnable(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || !args[0].isNumber())
	{
		ScriptError(dbg, "Usage: enable <id>");
		return;
	}
	if (!NoMoreArgs(dbg, args, 1)) return;
	if (dbg.enableById(IdOf(args[0]), true))
		dbg.io().write("Enabled %" PRIu64 "\n", args[0].numValue);
	else
		ScriptFailure(dbg, "No breakpoint/watchpoint with id %" PRIu64, args[0].numValue);
}

void CmdCommands(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || !args[0].isNumber())
	{
		ScriptError(dbg, "Usage: commands <id>");
		return;
	}
	if (!NoMoreArgs(dbg, args, 1)) return;

	uint32_t id;
	if (!NumberArg(dbg, args[0], id)) return;

	if (dbg.scriptMode())
	{
		/* The command list is read from the console, not from the script, so
		   the following script lines would run immediately instead. */
		ScriptError(dbg, "Error: 'commands' blocks are not supported in unattended scripts "
						 "(use 'on text \"x\" do <cmd>' or 'if text \"x\" then <cmd>')");
	}

	/* Find the breakpoint */
	bool found = false;
	for (auto &bp : const_cast<std::vector<Debugger::Breakpoint> &>(dbg.breakpoints()))
	{
		if (bp.id == id)
		{
			bp.commands.clear();
			dbg.io().write("Enter commands for breakpoint %u, one per line.\n", id);
			dbg.io().write("Type 'end' to finish.\n");

			char buf[1024];
			while (dbg.io().readLine(buf, sizeof(buf)))
			{
				size_t len = std::strlen(buf);
				if (len > 0 && buf[len - 1] == '\n') buf[len - 1] = '\0';
				if (std::strcmp(buf, "end") == 0) break;
				bp.commands.push_back(buf);
			}
			found = true;
			break;
		}
	}

	if (!found) ScriptFailure(dbg, "No breakpoint with id %u", id);
}

void CmdIgnore(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.size() < 2 || !args[0].isNumber() || !args[1].isNumber())
	{
		ScriptError(dbg, "Usage: ignore <breakpoint-id> <count>");
		return;
	}
	if (!NoMoreArgs(dbg, args, 2)) return;

	uint32_t id, count;
	if (!NumberArg(dbg, args[0], id) || !NumberArg(dbg, args[1], count)) return;

	for (auto &bp : dbg.breakpoints())
	{
		if (bp.id == id)
		{
			bp.ignoreCount = count;
			dbg.io().write("Will ignore next %u crossings of breakpoint %u.\n", count, id);
			return;
		}
	}
	ScriptFailure(dbg, "No breakpoint %u.", id);
}

void CmdTbreak(Debugger &dbg, const std::vector<Token> &args)
{
	// Create a regular breakpoint, then mark it temporary
	if (AddBreak(dbg, args)) dbg.breakpoints().back().temporary = true;
}

void CmdShowtext(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		// Toggle
		bool now = !ScriptShowTextGet();
		ScriptShowTextSet(now);
		dbg.io().write("showtext %s\n", now ? "on" : "off");
		return;
	}
	if (!NoMoreArgs(dbg, args, 1)) return;
	if (args[0].isWord("on"))
		ScriptShowTextSet(true);
	else if (args[0].isWord("off"))
		ScriptShowTextSet(false);
	else
	{
		ScriptError(dbg, "Usage: showtext [on|off]");
		return;
	}
	dbg.io().write("showtext %s\n", ScriptShowTextGet() ? "on" : "off");
}

void CmdScreenshot(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd() || args[0].text.empty())
	{
		ScriptError(dbg, "Usage: screenshot <filename>");
		return;
	}
	if (!NoMoreArgs(dbg, args, 1)) return;
	std::string path = ScriptOutputPath(args[0].text);
	if (SaveScreenshot(path))
		dbg.io().write("Screenshot saved: %s\n", AbsoluteOutputPath(path).c_str());
	else
	{
		ScriptFailure(dbg, "Error: failed to save screenshot to '%s'", path.c_str());
	}
}
