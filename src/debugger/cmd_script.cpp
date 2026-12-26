// Script commands — wait, fail for automated scripting.
#include "debugger/cmd_script.h"
#include "cpu/debug_read.h"
#include "debugger/script_error.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "debugger/symbols.h"
#include "debugger/bp_screen.h"
#include "debugger/script_keymap.h"
#include "debugger/settings.h"
#include "debugger/duration.h"
#include "debugger/script_mouse.h"
#include "debugger/script_paths.h"
#include "debugger/text_history.h"

#include "core/exit_status.h"
#include "core/extn_extfs.h"
#include "core/machine.h"
#include "core/ict_scheduler.h"
#include "core/rig.h"
#include "guest/guest_dialog.h"
#include "platform/platform.h"
#include "platform/keycodes.h"
#include "platform/common/event_queue.h"
#include "util/macroman.h"

#include <algorithm>
#include <cctype>
#include <cinttypes>
#ifdef _WIN32
#include <io.h> /* _isatty */
#else
#include <unistd.h>
#endif
#include <cstdarg>
#include <cstdlib>

uint64_t ScriptUnitsPerSecond()
{
	/* A Mac Plus runs 130240 CPU cycles per 60.147 Hz tick = 7,833,600 Hz;
	   faster models multiply that by clockMult. */
	int mult = g_rig ? g_rig->config().clockMult : 1;
	return 7'833'600ull * static_cast<uint64_t>(mult) * kCycleScale;
}

static ScaledCycleCount ScriptUnitsPerGuestTick();

ScaledCycleCount ScriptDefaultTimeout()
{
	uint64_t v = kDefaultScriptTimeoutUnset;
	SettingGetUInt64("default-timeout", v);
	if (v == kDefaultScriptTimeoutUnset)
		return kDefaultScriptTimeoutTicks * ScriptUnitsPerGuestTick();
	return v;
}

/* Emulated time as seconds, for messages. */
static double EmuSeconds(uint64_t units)
{
	return static_cast<double>(units) / static_cast<double>(ScriptUnitsPerSecond());
}

bool ShownSetting(std::string_view name, std::string &out)
{
	if (!SettingFormat(name, out)) return false;
	uint64_t v = 0;
	if (!SettingGetUInt64(name, v) || v == kDefaultScriptTimeoutUnset) return true;
	if (v == 0)
	{
		out = "off";
		return true;
	}
	char seconds[48];
	std::snprintf(seconds, sizeof(seconds), " (%.3f s)", EmuSeconds(v));
	out += seconds;
	return true;
}

/* "file:line: command" of the script line being executed, for failure messages. */
static std::string s_originOverride;

void ScriptSetOriginOverride(const std::string &origin)
{
	s_originOverride = origin;
}

static std::string CurrentOrigin(const Debugger &dbg)
{
	if (!s_originOverride.empty()) return s_originOverride;
	const ScriptLine *l = dbg.currentScriptLine();
	return l ? ScriptLineOrigin(*l) : "(typed at the prompt)";
}

std::string ScriptLineOrigin(const ScriptLine &l)
{
	size_t b = l.text.find_first_not_of(" \t");
	std::string cmd = b == std::string::npos ? std::string() : l.text.substr(b);
	if (l.file.empty()) return cmd;
	return l.file + ":" + std::to_string(l.line) + ": " + cmd;
}

/* What a failing script prints after its message: where the failing command
   is, and the text the guest drew last (what it was actually doing). */
void ScriptPrintFailureContext(Debugger &dbg, const std::string &origin)
{
	dbg.io().write("  at %s\n", origin.c_str());
	auto s = FormatTextHistory(ScriptTextHistory(), 10, ScriptUnitsPerSecond());
	dbg.io().write("%s", s.c_str());
}

static void ReportScriptError(Debugger &dbg, int status, const char *fmt, va_list ap)
{
	dbg.io().vwrite(fmt, ap);
	dbg.io().write("\n");
	if (!dbg.scriptMode()) return;
	dbg.io().write("FAIL: %s\n  at %s\n",
				   status == kExitBadUsage ? "bad script command" : "script command failed",
				   CurrentOrigin(dbg).c_str());
	std::exit(status);
}

void ScriptError(Debugger &dbg, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	ReportScriptError(dbg, kExitBadUsage, fmt, ap);
	va_end(ap);
}

void ScriptFailure(Debugger &dbg, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	ReportScriptError(dbg, kExitScriptFailed, fmt, ap);
	va_end(ap);
}

bool NumberArg(Debugger &dbg, const Token &t, uint32_t &out)
{
	if (t.asU32(out)) return true;
	ScriptError(dbg, "Error: '%s' is not a number from 0 to 4294967295", t.text.c_str());
	return false;
}

bool NoMoreArgs(Debugger &dbg, const std::vector<Token> &args, size_t idx)
{
	if (idx >= args.size() || args[idx].isEnd()) return true;
	const std::string rest = JoinTokens(args, idx); // the surplus as it was written
	ScriptError(dbg, "Error: unexpected '%s' (quote text and paths that hold spaces, '-' or '/')",
				rest.c_str());
	return false;
}

bool ParseScriptTime(const std::vector<Token> &args, size_t idx, uint64_t &out, size_t &used)
{
	if (!ParseDurationTokens(args, idx, ScriptUnitsPerSecond(), out, used,
							 ScriptUnitsPerGuestTick()))
		return false;
	out = std::min(out, kLongestScriptTime);
	return true;
}

/* The message for a time that ParseScriptTime() would not take. */
static void TimeError(Debugger &dbg, const std::vector<Token> &args, size_t idx, const char *what)
{
	std::string text;
	if (idx < args.size() && !args[idx].isEnd()) text = args[idx].text;
	if (idx + 1 < args.size() && args[idx + 1].glued && !args[idx + 1].isEnd())
		text += args[idx + 1].text;
	ScriptError(dbg,
				"Error: cannot parse %s '%s' (use 5s, 500ms, 2t (guest ticks), 100k, 1M, off "
				"or a number of units)",
				what, text.c_str());
}


static constexpr uint32_t kCurApName = 0x0910; // Str31: the running application
/* The application's resource file.  _Launch writes CurApName before it finds
   out whether it can start the program, and leaves -1 here when it cannot (the
   Finder then shows "busy or damaged" until a button is pressed). */
static constexpr uint32_t kCurApRefNum = 0x0900;
/* How long both have to hold, so that the moment between the two is not read
   as success. */
static constexpr uint64_t kLaunchSettleTicks = 30;

static std::string RunningApplication()
{
	std::string name;
	const uint8_t len = std::min<uint8_t>(DbgByte(kCurApName), 31);
	for (uint8_t i = 1; i <= len; ++i)
		name += static_cast<char>(DbgByte(kCurApName + i));
	return name;
}

static bool HasResourceFile()
{
	const int16_t refNum =
		static_cast<int16_t>(DbgByte(kCurApRefNum) << 8 | DbgByte(kCurApRefNum + 1));
	return refNum > 0;
}

static std::string PrintableName(const std::string &macRoman)
{
	return UTF8FromMacRoman({reinterpret_cast<const uint8_t *>(macRoman.data()), macRoman.size()});
}

/* HFS names ignore case (ASCII is what a script can be expected to write). */
static bool SameName(const std::string &a, const std::string &b)
{
	return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y)
					  { return std::tolower(x) == std::tolower(y); });
}

/* Once per tick: has a launched program appeared? */
static void CheckLaunches(Debugger &dbg)
{
	if (ExtFS_GuestCmdPending()) return; // the guest has not taken it yet
	for (auto &bp : dbg.breakpoints())
	{
		if (bp.kind != Debugger::Breakpoint::Kind::Launch || !bp.enabled) continue;
		if (!SameName(RunningApplication(), bp.textPattern) || !HasResourceFile())
		{
			bp.seenSince = 0;
			continue;
		}
		if (bp.seenSince == 0) bp.seenSince = g_ict.getCurrent();
		if (g_ict.getCurrent() - bp.seenSince < kLaunchSettleTicks * ScriptUnitsPerGuestTick())
			continue;
		const bool scriptOwned = bp.scriptOwned;
		dbg.io().write("Launched: %s\n", bp.what.c_str());
		dbg.deleteById(bp.id);
		if (scriptOwned) // the script (or the prompt) was waiting for this
		{
			dbg.stop("");
			dbg.tryResumeScript(nullptr);
		}
		return;
	}
}

static void WaitUsage(Debugger &dbg)
{
	ScriptError(dbg,
				"Usage: wait text \"pattern\" [timeout]\n"
				"       wait screen \"ref.png\" [timeout] [percent]\n"
				"       wait for <duration>\n"
				"       wait off [timeout]\n"
				"       wait <addr|symbol> [timeout]\n"
				"       wait trap <name> [timeout]\n"
				"  duration/timeout: 5s, 500ms, 2t (guest ticks), 1M, 100k, off, or raw units");
}

bool ParsePositiveTime(Debugger &dbg, const std::vector<Token> &args, size_t idx, uint64_t &out,
					   size_t &used, const char *what)
{
	if (!ParseScriptTime(args, idx, out, used))
	{
		TimeError(dbg, args, idx, what);
		return false;
	}
	if (out != 0) return true;
	ScriptError(dbg, "Error: %s must be more than 0 ('off' and 'none' are for timeouts)", what);
	return false;
}

/* Parse an optional timeout at args[idx]; advances idx past it.  Absent: the
   default-timeout setting; "off": 0 (no timeout).  False (after printing an
   error) when a token is present but is not a duration. */
static bool ParseWaitBudget(Debugger &dbg, const std::vector<Token> &args, size_t &idx,
							ScaledCycleCount &budget)
{
	budget = ScriptDefaultTimeout();
	if (idx >= args.size() || args[idx].isEnd()) return true;
	if (args[idx].isWord("recent")) return true; // no timeout given
	uint64_t v;
	size_t used;
	if (!ParseScriptTime(args, idx, v, used))
	{
		TimeError(dbg, args, idx, "timeout");
		return false;
	}
	idx += used;
	budget = v;
	return true;
}

/* The timeout at args[idx], if any, applied to the breakpoint. */
static bool ParseDeadline(Debugger &dbg, const std::vector<Token> &args, size_t &idx,
						  Debugger::Breakpoint &bp)
{
	ScaledCycleCount budget = 0;
	if (!ParseWaitBudget(dbg, args, idx, budget)) return false;
	bp.timeoutBudget = budget;
	bp.timeoutAt = budget == 0 ? 0 : g_ict.getCurrent() + budget;
	return true;
}

/* `recent [<window>]` at args[idx]: text drawn shortly before counts too.
   False when there is nothing left to wait for (it was drawn, or a bad window). */
static bool CheckRecentText(Debugger &dbg, const std::vector<Token> &args, size_t idx,
							const std::string &pattern)
{
	if (idx >= args.size() || !args[idx].isWord("recent")) return NoMoreArgs(dbg, args, idx);
	const uint64_t hz = ScriptUnitsPerSecond();
	uint64_t window = kDefaultRecentSeconds * hz;
	size_t used = 0;
	if (idx + 1 < args.size() && !args[idx + 1].isEnd() &&
		!ParsePositiveTime(dbg, args, idx + 1, window, used, "the window after 'recent'"))
		return false;
	if (!NoMoreArgs(dbg, args, idx + 1 + used)) return false;
	ScaledCycleCount now = g_ict.getCurrent();
	uint64_t since = window > now ? 0 : now - window;
	auto *rec = ScriptTextHistory().find(pattern, since);
	if (!rec) return true;
	dbg.io().write("Text already drawn %.3f s ago (%s): \"%s\"\n", EmuSeconds(now - rec->time),
				   rec->trap.c_str(), rec->text.c_str());
	return false;
}

/* The WaitFor* helpers fill in the breakpoint for one kind of wait.  False:
   nothing to arm (an error was printed, or the condition already holds). */
static bool WaitForText(Debugger &dbg, const std::vector<Token> &args, Debugger::Breakpoint &bp)
{
	if (args.size() < 2 || args[1].isEnd() || args[1].text.empty())
	{
		WaitUsage(dbg);
		return false;
	}
	bp.kind = Debugger::Breakpoint::Kind::Text;
	bp.textPattern = args[1].text;
	bp.what = "text \"" + bp.textPattern + "\"";
	size_t idx = 2;
	if (!ParseDeadline(dbg, args, idx, bp)) return false;
	return CheckRecentText(dbg, args, idx, bp.textPattern);
}

/* A number written after a picture, without a unit: how much of it has to
   match, in percent ("95" or "95%"). */
static bool IsPercent(const std::vector<Token> &args, size_t idx)
{
	if (!args[idx].isNumber()) return false;
	if (idx + 1 < args.size() && args[idx + 1].isOperator("%")) return true;
	if (idx + 1 < args.size() && args[idx + 1].isWord() &&
		(IsDurationUnit(args[idx + 1].text) || args[idx + 1].glued))
		return false;
	/* 0 has always meant "no timeout"; above 100 it can only be units */
	return args[idx].numValue >= 1 && args[idx].numValue <= 100;
}

bool ParseScreenPercent(Debugger &dbg, const std::vector<Token> &args, size_t &idx,
						ScreenMatcher &matcher)
{
	if (!args[idx].isNumber() || args[idx].numValue > 100)
	{
		ScriptError(dbg, "Error: the match percentage after a picture is 0 to 100, not '%s'",
					args[idx].text.c_str());
		return false;
	}
	matcher.threshold = static_cast<float>(args[idx].numValue);
	++idx;
	if (idx < args.size() && args[idx].isOperator("%")) ++idx;
	return true;
}

/* `wait for`, `wait screen` and `wait trap` need a word after them */
static bool HasWaitArgument(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.size() >= 2 && !args[1].isEnd()) return true;
	WaitUsage(dbg);
	return false;
}

bool ResolveTarget(Debugger &dbg, const Token &target, uint32_t &addr, uint16_t &trapWord,
				   uint16_t &subtrapSel)
{
	if (target.isNumber()) return NumberArg(dbg, target, addr);
	if (SymbolsResolve(target.text, addr, trapWord, subtrapSel)) return true;
	ScriptError(dbg, "Cannot resolve '%s'", target.text.c_str());
	return false;
}

static bool WaitForScreen(Debugger &dbg, const std::vector<Token> &args, Debugger::Breakpoint &bp)
{
	if (!HasWaitArgument(dbg, args)) return false;
	bp.kind = Debugger::Breakpoint::Kind::Screen;
	bp.what = "screen \"" + args[1].text + "\"";
	if (!bp.screenMatcher.loadReference(args[1].text))
	{
		ScriptError(dbg, "Error: cannot load reference PNG '%s'", args[1].text.c_str());
		return false;
	}
	/* A timeout and a percentage, each at most once, in either order */
	size_t idx = 2;
	bool havePercent = false, haveTime = false;
	ScaledCycleCount budget = ScriptDefaultTimeout();
	while (idx < args.size() && !args[idx].isEnd())
	{
		if (!havePercent && (IsPercent(args, idx) || haveTime))
		{
			if (!ParseScreenPercent(dbg, args, idx, bp.screenMatcher)) return false;
			havePercent = true;
		}
		else if (!haveTime)
		{
			if (!ParseWaitBudget(dbg, args, idx, budget)) return false;
			haveTime = true;
		}
		else
			return NoMoreArgs(dbg, args, idx);
	}
	bp.timeoutBudget = budget;
	bp.timeoutAt = budget == 0 ? 0 : g_ict.getCurrent() + budget;
	return true;
}

/* `wait for <duration>` sets a cycle breakpoint of its own. */
static void WaitForDuration(Debugger &dbg, const std::vector<Token> &args)
{
	const uint64_t hz = ScriptUnitsPerSecond();
	uint64_t dur;
	size_t used;
	if (args.size() < 2 || args[1].isEnd())
	{
		WaitUsage(dbg);
		return;
	}
	if (!ParsePositiveTime(dbg, args, 1, dur, used, "the duration")) return;
	if (!NoMoreArgs(dbg, args, 1 + used)) return;
	ScaledCycleCount target = g_ict.getCurrent() + dur;
	uint32_t id = dbg.setCycleBreak(target, true);
	dbg.io().write("Waiting %'" PRIu64 " units = %.3f s emulated (bp %u)...\n", dur,
				   static_cast<double>(dur) / static_cast<double>(hz), id);
	dbg.setRunning();
}

static bool WaitForTrap(Debugger &dbg, const std::vector<Token> &args, Debugger::Breakpoint &bp)
{
	if (!HasWaitArgument(dbg, args)) return false;
	uint32_t addr = 0;
	uint16_t trapWord = 0;
	uint16_t subtrapSel = 0;
	if (!SymbolsResolve(args[1].text, addr, trapWord, subtrapSel))
	{
		ScriptError(dbg, "Cannot resolve '%s'", args[1].text.c_str());
		return false;
	}
	bp.kind = Debugger::Breakpoint::Kind::Trap;
	bp.trapWord = trapWord;
	bp.subtrapSelector = subtrapSel;
	size_t idx = 2;
	return ParseDeadline(dbg, args, idx, bp) && NoMoreArgs(dbg, args, idx);
}

static bool WaitForAddress(Debugger &dbg, const std::vector<Token> &args, Debugger::Breakpoint &bp)
{
	uint32_t addr = 0;
	uint16_t trapWord = 0;
	uint16_t subtrapSel = 0;
	if (args[0].isNumber() && args.size() > 1 && args[1].glued && args[1].isWord())
	{
		// "wait 5s": a number and its unit, not an address and a timeout
		ScriptError(dbg, "Error: '%s%s' is not an address; to wait for a time: wait for 5s",
					args[0].text.c_str(), args[1].text.c_str());
		return false;
	}
	if (!args[0].isNumber() && !args[0].isWord())
	{
		WaitUsage(dbg);
		return false;
	}
	if (!ResolveTarget(dbg, args[0], addr, trapWord, subtrapSel)) return false;
	if (trapWord != 0)
	{
		bp.kind = Debugger::Breakpoint::Kind::Trap;
		bp.trapWord = trapWord;
		bp.subtrapSelector = subtrapSel;
	}
	else
	{
		bp.kind = Debugger::Breakpoint::Kind::Address;
		bp.address = addr;
	}
	size_t idx = 1;
	return ParseDeadline(dbg, args, idx, bp) && NoMoreArgs(dbg, args, idx);
}

/* Add the breakpoint a wait is for and let the machine run. */
static void ArmWait(Debugger &dbg, Debugger::Breakpoint &&bp)
{
	const ScaledCycleCount budget = bp.timeoutBudget;
	uint32_t id = dbg.addBreakpoint(std::move(bp));
	if (budget == 0)
		dbg.io().write("Waiting (bp %u, no timeout)...\n", id);
	else
		dbg.io().write("Waiting (bp %u, timeout %.3f s emulated = %" PRIu64 " units)...\n", id,
					   static_cast<double>(budget) / static_cast<double>(ScriptUnitsPerSecond()),
					   budget);
	dbg.setRunning();
}

/* wait and expect: `expect` only takes `text` and `screen`, and running out
   of time is reported as a failed expectation. */
static void DoWait(Debugger &dbg, const std::vector<Token> &args, bool expect)
{
	if (args.empty() || args[0].isEnd())
	{
		WaitUsage(dbg);
		return;
	}

	Debugger::Breakpoint bp;
	bp.enabled = true;
	bp.temporary = true;
	bp.scriptOwned = true;
	bp.expect = expect;
	bp.origin = CurrentOrigin(dbg);

	bool arm = false;
	if (args[0].isWord("text"))
		arm = WaitForText(dbg, args, bp);
	else if (args[0].isWord("screen"))
		arm = WaitForScreen(dbg, args, bp);
	else if (args[0].isWord("off"))
	{
		bp.kind = Debugger::Breakpoint::Kind::PowerOff;
		size_t idx = 1;
		arm = ParseDeadline(dbg, args, idx, bp) && NoMoreArgs(dbg, args, idx);
	}
	else if (args[0].isWord("for"))
		WaitForDuration(dbg, args);
	else if (args[0].isWord("trap"))
		arm = WaitForTrap(dbg, args, bp);
	else
		arm = WaitForAddress(dbg, args, bp);
	if (arm) ArmWait(dbg, std::move(bp));
}

void CmdWait(Debugger &dbg, const std::vector<Token> &args)
{
	DoWait(dbg, args, false);
}

/* expect text "x" [timeout] [recent [window]]
   expect screen "ref.png" [timeout] [pct]
   Like wait, but not meeting the condition in time is a failed expectation:
   a message with the script line and the recent text, exit status 1. */
void CmdExpect(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || !(args[0].isWord("text") || args[0].isWord("screen")))
	{
		ScriptError(dbg,
					"Usage: expect text \"pattern\" [timeout] [recent [window]]\n"
					"       expect screen \"ref.png\" [timeout] [percent]");
		return;
	}
	DoWait(dbg, args, true);
}

void ScriptLogMessage(Debugger &dbg, const std::vector<Token> &args)
{
	std::string msg;
	for (const auto &t : args)
	{
		if (t.isEnd()) break;
		if (!msg.empty()) msg += ' ';
		msg += t.text;
	}
	dbg.io().write("[%9.3fs] %s\n", EmuSeconds(g_ict.getCurrent()), msg.c_str());
}

void CmdClear(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || !args[0].isWord("text"))
	{
		ScriptError(dbg,
					"Usage: clear text   (forget the text drawn so far; see wait text ... recent)");
		return;
	}
	if (!NoMoreArgs(dbg, args, 1)) return;
	ScriptTextHistory().clear();
	dbg.io().write("Cleared the recent-text buffer\n");
}

void CmdTimeout(Debugger &dbg, const std::vector<Token> &args)
{
	uint64_t units;
	size_t used;
	if (args.empty() || args[0].isEnd())
	{
		ScriptError(dbg, "Usage: timeout <duration>   (5s, 500ms, 2t, 1M, off, or raw units)");
		return;
	}
	if (!ParseScriptTime(args, 0, units, used))
	{
		TimeError(dbg, args, 0, "timeout");
		return;
	}
	if (!NoMoreArgs(dbg, args, used)) return;
	SettingSetUInt64("default-timeout", units);
	std::string val;
	ShownSetting("default-timeout", val);
	dbg.io().write("default-timeout = %s\n", val.c_str());
}

void CmdFail(Debugger &dbg, const std::vector<Token> &args)
{
	std::string msg = "script failed";
	if (!args.empty() && !args[0].isEnd())
	{
		if (!NoMoreArgs(dbg, args, 1)) return;
		msg = args[0].text;
	}

	dbg.io().write("FAIL: %s\n", msg.c_str());
	ScriptPrintFailureContext(dbg, CurrentOrigin(dbg));

	// Save a failure screenshot
	SaveScreenshot(ScriptOutputPath("fail-screenshot.png"));

	std::exit(kExitScriptFailed);
}

/* Says which wait, expect or launch ran out of time */
static void ReportTimeout(Debugger &dbg, const Debugger::Breakpoint &bp)
{
	const double secs =
		static_cast<double>(bp.timeoutBudget) / static_cast<double>(ScriptUnitsPerSecond());
	const bool launch = bp.kind == Debugger::Breakpoint::Kind::Launch;
	if (launch && ExtFS_GuestCmdPending())
		dbg.io().write("LAUNCH FAILED: %s: the guest never took it (is the INIT "
						"installed?)\n",
						bp.what.c_str());
	else if (launch && SameName(RunningApplication(), bp.textPattern) && !HasResourceFile())
		/* _Launch names the program before it finds it cannot start it */
		dbg.io().write("LAUNCH FAILED: %s: the guest could not start it in %.3f s emulated "
						"(not an application, damaged, or too little memory?)\n",
						bp.what.c_str(), secs);
	else if (launch)
		dbg.io().write("LAUNCH FAILED: %s: not running after %.3f s emulated; the running "
						"program is \"%s\"\n",
						bp.what.c_str(), secs, PrintableName(RunningApplication()).c_str());
	else if (bp.expect)
		dbg.io().write("EXPECT FAILED: %s not seen within %.3f s emulated (%" PRIu64 " units)\n",
						bp.what.c_str(), secs, bp.timeoutBudget);
	else
		dbg.io().write("TIMEOUT: wait (bp %u) expired after %.3f s emulated (%" PRIu64
						" units)\n",
						bp.id, secs, bp.timeoutBudget);
	if (!bp.what.empty() && !bp.expect && !launch)
		dbg.io().write("  waiting for: %s\n", bp.what.c_str());
}

/* A person at a terminal or a connected client, to whom the prompt can go
   back.  A script, or lines piped in, has only the exit status. */
static bool SomeoneAtThePrompt(Debugger &dbg)
{
	if (dbg.scriptMode()) return false;
#ifdef _WIN32
	return dbg.io().isSocket() || _isatty(_fileno(stdin)) != 0;
#else
	return dbg.io().isSocket() || isatty(STDIN_FILENO) != 0;
#endif
}

void CheckScriptTimeouts()
{
	auto *dbg = Debugger::instance();
	if (!dbg) return;

	CheckLaunches(*dbg);

	auto &bps = dbg->breakpoints();
	ScaledCycleCount now = g_ict.getCurrent();

	for (size_t i = 0; i < bps.size(); ++i)
	{
		auto &bp = bps[i];
		if (!bp.scriptOwned && bp.kind != Debugger::Breakpoint::Kind::Launch) continue;
		if (!bp.enabled) continue;
		if (bp.timeoutAt == 0) continue;
		if (now < bp.timeoutAt) continue;

		// Timeout fired!
		ReportTimeout(*dbg, bp);
		ScriptPrintFailureContext(*dbg, bp.origin);

		SaveScreenshot(ScriptOutputPath("timeout-screenshot.png"));

		const bool launch = bp.kind == Debugger::Breakpoint::Kind::Launch;
		const int status = bp.expect || launch ? kExitScriptFailed : kExitTimeout;
		const bool background = !bp.scriptOwned;
		uint32_t bpId = bp.id;
		dbg->deleteById(bpId);

		/* A launch that fails at the prompt has always given it back, piped or not */
		if (SomeoneAtThePrompt(*dbg) || (launch && !dbg->scriptMode()))
		{
			if (!background) dbg->stop("");
			return;
		}
		// With no one there, exit with error (the status says which)
		std::exit(status);
	}
}

void CmdType(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd() || args[0].text.empty())
	{
		ScriptError(dbg, "Usage: type \"text\"");
		return;
	}
	if (!NoMoreArgs(dbg, args, 1)) return;

	// Convert UTF-8 argument to MacRoman for key lookup
	std::string macRoman = MacRomanFromUTF8(args[0].text);
	ScaledCycleCount t = EventQ_LatestKeyTime() + 160000;

	/* A character the Mac cannot type is left out, or typed as '?'; an
	   unattended script must not carry on as if it had been typed */
	const auto &text = args[0].text;
	if (std::count(macRoman.begin(), macRoman.end(), '?') >
			std::count(text.begin(), text.end(), '?') ||
		std::any_of(macRoman.begin(), macRoman.end(), [](char c)
					{ return CharToMacKey(static_cast<uint8_t>(c)).first == 0xFF; }))
	{
		ScriptError(dbg, "Error: no key types one of the characters in \"%s\"", text.c_str());
		return; // at the prompt: type nothing rather than part of it
	}

	for (uint8_t ch : macRoman)
	{
		auto [keycode, needShift] = CharToMacKey(ch);
		if (keycode == 0xFF) continue; // unmappable

		if (needShift) EventQ_Push({t, EvtQElKind::Key, {.press = {MKC_Shift, true}}});
		EventQ_Push({t, EvtQElKind::Key, {.press = {keycode, true}}});
		EventQ_Push({t + 80000, EvtQElKind::Key, {.press = {keycode, false}}});
		if (needShift) EventQ_Push({t + 80000, EvtQElKind::Key, {.press = {MKC_Shift, false}}});
		t += 160000; // ~20ms inter-key gap at 8 MHz
	}

	dbg.io().write("type \"%s\"\n", args[0].text.c_str());
}

static bool ParseHold(Debugger &dbg, const std::vector<Token> &args, size_t idx, bool &given,
					  ScaledCycleCount &hold);

void CmdKey(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		ScriptError(dbg,
					"Usage: key <keyspec> [hold <duration>]  (e.g. cmd-S, return, cmd-shift-N)");
		return;
	}

	// Reconstruct keyspec from tokens (tokenizer splits on '-'), up to `hold`
	std::string spec;
	size_t i = 0;
	for (; i < args.size(); ++i)
	{
		if (args[i].isEnd() || (args[i].isWord("hold") && !args[i].quoted)) break;
		spec += args[i].text;
	}

	/* Without `hold` the key stays down for two of the guest's ticks, so
	   that software polling the keyboard (GetKeys, KeyMap) once a tick sees it:
	   the guest takes the press at a tick boundary, up to one tick late. */
	bool holdGiven = false;
	ScaledCycleCount hold = 2 * ScriptUnitsPerGuestTick();
	if (!ParseHold(dbg, args, i, holdGiven, hold)) return;

	KeySpec ks = ParseKeySpec(spec);
	if (ks.keycode == 0xFF)
	{
		ScriptError(dbg, "Error: cannot resolve key '%s'", spec.c_str());
		return;
	}

	ScaledCycleCount t = EventQ_LatestKeyTime() + 160000;
	for (const auto &e : PlanKeyPress(ks.modifiers, ks.keycode, hold))
		EventQ_Push({t + e.dt, EvtQElKind::Key, {.press = {e.key, e.down}}});

	if (holdGiven)
		dbg.io().write("Key: %s hold %.3f s\n", spec.c_str(),
					   static_cast<double>(hold) / static_cast<double>(ScriptUnitsPerSecond()));
	else
		dbg.io().write("Key: %s\n", spec.c_str());
}

void CmdClearKeys(Debugger &dbg, const std::vector<Token> &args)
{
	if (!NoMoreArgs(dbg, args, 0)) return;
	EventQ_ClearFutureKeys();
	dbg.io().write("Cleared pending key events\n");
}

/* ── Guest commands ────────────────────────────────── */

static std::string s_guestCmdOrigin;

const std::string &ScriptGuestCmdOrigin()
{
	return s_guestCmdOrigin;
}

static void QueueGuestCmd(Debugger &dbg, uint8_t cmd, const std::string &path = {})
{
	if (!ExtFS_QueueGuestCmd(cmd, path))
		ScriptFailure(dbg, "Error: the guest has not yet taken the previous launch, exittoshell or "
						   "shutdown (is the INIT installed?)");
	s_guestCmdOrigin = CurrentOrigin(dbg);
}

/* launch "path" [timeout]: ask the guest, then wait until the program named is
   the one running.  From an `on text` handler the script is already waiting
   for something else, so the check runs beside that wait. */
void CmdLaunch(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd() || args[0].text.empty())
	{
		ScriptError(dbg, "Usage: launch \"Volume:folder:program\" [timeout]");
		return;
	}
	const std::string path = MacRomanFromUTF8(args[0].text);
	const std::string name = path.substr(path.rfind(':') + 1);
	if (name.empty() || name.size() > 31 || path.size() > 255)
	{
		ScriptError(dbg, "Error: \"%s\" is not a path to a program", args[0].text.c_str());
		return;
	}
	uint64_t budget = kDefaultLaunchTicks * ScriptUnitsPerGuestTick();
	if (args.size() > 1 && !args[1].isEnd())
	{
		size_t used;
		if (!ParseScriptTime(args, 1, budget, used))
		{
			TimeError(dbg, args, 1, "timeout");
			return;
		}
		if (!NoMoreArgs(dbg, args, 1 + used)) return;
	}

	Debugger::Breakpoint bp;
	bp.enabled = true;
	bp.temporary = true;
	bp.scriptOwned = s_originOverride.empty();
	bp.kind = Debugger::Breakpoint::Kind::Launch;
	bp.textPattern = name;
	bp.what = "launch \"" + args[0].text + "\"";
	bp.origin = CurrentOrigin(dbg);
	bp.timeoutBudget = budget;
	bp.timeoutAt = budget == 0 ? 0 : g_ict.getCurrent() + budget;

	QueueGuestCmd(dbg, 1, path);
	dbg.io().write("Queued launch: %s\n", args[0].text.c_str());
	const bool wait = bp.scriptOwned;
	dbg.addBreakpoint(std::move(bp));
	if (wait) dbg.setRunning();
}

void CmdExitToShell(Debugger &dbg, const std::vector<Token> &args)
{
	if (NoMoreArgs(dbg, args, 0)) QueueGuestCmd(dbg, 2);
}

void CmdShutdown(Debugger &dbg, const std::vector<Token> &args)
{
	if (NoMoreArgs(dbg, args, 0)) QueueGuestCmd(dbg, 3);
}

/* ── Mouse ─────────────────────────────────────────── */

/* Units in 1/60 s of script time, the spacing of mouse gestures.  The mouse
   device takes one event per guest tick, which is this long only at
   --speed=0; see ScriptUnitsPerGuestTick(). */
static ScaledCycleCount ScriptUnitsPerTick()
{
	int mult = g_rig ? g_rig->config().clockMult : 1;
	return 130240ull * static_cast<ScaledCycleCount>(mult) * kCycleScale;
}

/* Units from one of the guest's ticks (its vertical blank) to the next: with
   --speed=N the CPU runs 2^N ticks' worth of cycles in between.  "All out"
   counts as the fastest step. */
static ScaledCycleCount ScriptUnitsPerGuestTick()
{
	return ScriptUnitsPerTick() << std::min<int>(g_speedValue, 5);
}

/* When the last scripted mouse gesture finishes.  New gestures start after
   it so they cannot overtake gestures that are still queued. */
static ScaledCycleCount s_mouseTail = 0;

static void QueueMousePlan(const std::vector<MouseStep> &plan)
{
	ScaledCycleCount base = std::max(g_ict.getCurrent(), s_mouseTail);
	for (const auto &st : plan)
	{
		if (st.kind == EvtQElKind::MousePos)
			EventQ_Push({base + st.dt, EvtQElKind::MousePos, {.pos = {st.h, st.v}}});
		else
			EventQ_Push({base + st.dt, EvtQElKind::MouseButton, {.press = {0, st.down}}});
	}
	s_mouseTail = base + PlanDuration(plan, ScriptUnitsPerTick());
}

/* Parse "x y" at args[idx]; true if both are numbers. */
static bool ParsePoint(const std::vector<Token> &args, size_t idx, int16_t &h, int16_t &v)
{
	if (idx + 1 >= args.size() || !args[idx].isNumber() || !args[idx + 1].isNumber()) return false;
	/* a QuickDraw coordinate; a larger number must not wrap round to one */
	if (args[idx].numValue > INT16_MAX || args[idx + 1].numValue > INT16_MAX) return false;
	h = static_cast<int16_t>(args[idx].numValue);
	v = static_cast<int16_t>(args[idx + 1].numValue);
	return true;
}

/* Parse an optional trailing "hold <duration>" at args[idx]. */
static bool ParseHold(Debugger &dbg, const std::vector<Token> &args, size_t idx, bool &given,
					  ScaledCycleCount &hold)
{
	given = false;
	if (idx >= args.size() || args[idx].isEnd()) return true;
	size_t used;
	uint64_t v;
	if (!args[idx].isWord("hold")) return NoMoreArgs(dbg, args, idx);
	if (idx + 1 >= args.size() || args[idx + 1].isEnd())
	{
		ScriptError(dbg, "Error: expected 'hold <duration>' (e.g. hold 500ms)");
		return false;
	}
	if (!ParsePositiveTime(dbg, args, idx + 1, v, used, "the time after 'hold'")) return false;
	if (!NoMoreArgs(dbg, args, idx + 1 + used)) return false;
	given = true;
	hold = v;
	return true;
}

static void ClickUsage(Debugger &dbg)
{
	ScriptError(dbg,
				"Usage: click button \"title\"\n"
				"       click <x> <y> [hold <duration>]");
}

static void DoDrag(Debugger &dbg, int16_t h1, int16_t v1, int16_t h2, int16_t v2, bool holdGiven,
				   ScaledCycleCount hold)
{
	const ScaledCycleCount hz = ScriptUnitsPerSecond();
	/* 10 steps, 0.1 s apart; dwell 0.3 s at the destination unless given */
	QueueMousePlan(PlanDrag(h1, v1, h2, v2, hz / 10, holdGiven ? hold : hz * 3 / 10,
							ScriptUnitsPerTick()));
	dbg.io().write("drag (%d,%d) -> (%d,%d)\n", h1, v1, h2, v2);
}

/* `click button "name"`: the centre of that button in the front dialog. */
static bool ButtonPoint(Debugger &dbg, const std::vector<Token> &args, int16_t &h, int16_t &v)
{
	if (args.size() < 2 || args[1].isEnd() || args[1].text.empty())
	{
		ClickUsage(dbg);
		return false;
	}
	if (!NoMoreArgs(dbg, args, 2)) return false;
	auto dlg = guest::readFrontDialog();
	if (!dlg)
	{
		ScriptFailure(dbg, "Error: front window is not a dialog");
		return false;
	}
	auto *btn = guest::findButton(*dlg, args[1].text);
	if (!btn)
	{
		ScriptFailure(dbg, "Error: no button matching \"%s\"", args[1].text.c_str());
		return false;
	}
	auto pt = guest::itemCenter(*dlg, *btn);
	h = pt.h;
	v = pt.v;
	dbg.io().write("click button \"%s\" at (%d,%d)\n", btn->text.c_str(), h, v);
	return true;
}

/* Plain click: position, then a button press/release pair.  The mouse device
   holds the button for at least 4 ticks (see script_mouse.h); use
   `click ... hold <duration>` or `drag` for menus. */
static void QueuePlainClick(int16_t h, int16_t v)
{
	ScaledCycleCount t = std::max(g_ict.getCurrent(), s_mouseTail);
	EventQ_Push({t, EvtQElKind::MousePos, {.pos = {h, v}}});
	EventQ_Push({t + 40000, EvtQElKind::MouseButton, {.press = {0, true}}});
	EventQ_Push({t + 120000, EvtQElKind::MouseButton, {.press = {0, false}}});
	s_mouseTail = t + 120000 + (kMouseButtonLockTicks + 1) * ScriptUnitsPerTick();
}

void CmdClick(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		ClickUsage(dbg);
		return;
	}

	int16_t clickH, clickV;

	if (args[0].isWord("button"))
	{
		if (!ButtonPoint(dbg, args, clickH, clickV)) return;
	}
	else if (ParsePoint(args, 0, clickH, clickV))
	{
		int16_t h2, v2;
		bool holdGiven = false;
		ScaledCycleCount hold = 0;
		if (ParsePoint(args, 2, h2, v2))
		{
			if (!ParseHold(dbg, args, 4, holdGiven, hold)) return;
			DoDrag(dbg, clickH, clickV, h2, v2, holdGiven, hold);
			return;
		}
		if (!ParseHold(dbg, args, 2, holdGiven, hold)) return;
		if (holdGiven)
		{
			QueueMousePlan(PlanClick(clickH, clickV, hold, ScriptUnitsPerTick()));
			dbg.io().write("click at (%d,%d) hold %.3f s\n", clickH, clickV,
						   static_cast<double>(hold) / static_cast<double>(ScriptUnitsPerSecond()));
			return;
		}
		dbg.io().write("click at (%d,%d)\n", clickH, clickV);
	}
	else
	{
		ClickUsage(dbg);
		return;
	}

	QueuePlainClick(clickH, clickV);
}

void CmdDrag(Debugger &dbg, const std::vector<Token> &args)
{
	int16_t h1, v1, h2, v2;
	if (!ParsePoint(args, 0, h1, v1) || !ParsePoint(args, 2, h2, v2))
	{
		ScriptError(dbg, "Usage: drag <x1> <y1> <x2> <y2> [hold <duration>]");
		return;
	}
	bool holdGiven = false;
	ScaledCycleCount hold = 0;
	if (!ParseHold(dbg, args, 4, holdGiven, hold)) return;
	DoDrag(dbg, h1, v1, h2, v2, holdGiven, hold);
}

void CmdMove(Debugger &dbg, const std::vector<Token> &args)
{
	int16_t h, v;
	if (!ParsePoint(args, 0, h, v))
	{
		ScriptError(dbg, "Usage: move <x> <y>");
		return;
	}
	if (!NoMoreArgs(dbg, args, 2)) return;
	QueueMousePlan(PlanMove(h, v));
	dbg.io().write("move to (%d,%d)\n", h, v);
}

void CmdMouseDown(Debugger &dbg, const std::vector<Token> &args)
{
	int16_t h, v;
	if (args.size() > 1 && !args[0].isEnd())
	{
		if (!ParsePoint(args, 0, h, v))
		{
			ScriptError(dbg, "Usage: mousedown [<x> <y>]");
			return;
		}
		if (!NoMoreArgs(dbg, args, 2)) return;
		ScaledCycleCount tick = ScriptUnitsPerTick();
		auto plan = PlanMove(h, v);
		auto press = PlanButton(true, tick);
		plan.insert(plan.end(), press.begin(), press.end());
		QueueMousePlan(plan);
		dbg.io().write("mousedown at (%d,%d)\n", h, v);
		return;
	}
	QueueMousePlan(PlanButton(true, ScriptUnitsPerTick()));
	dbg.io().write("mousedown\n");
}

void CmdMouseUp(Debugger &dbg, const std::vector<Token> &args)
{
	if (!NoMoreArgs(dbg, args, 0)) return;
	QueueMousePlan(PlanButton(false, ScriptUnitsPerTick()));
	dbg.io().write("mouseup\n");
}

static const char *itemTypeName(guest::DialogItemType t)
{
	switch (t)
	{
		case guest::DialogItemType::Button:
			return "button";
		case guest::DialogItemType::CheckBox:
			return "checkbox";
		case guest::DialogItemType::RadioButton:
			return "radio";
		case guest::DialogItemType::ResControl:
			return "control";
		case guest::DialogItemType::StaticText:
			return "static";
		case guest::DialogItemType::EditText:
			return "edit";
		case guest::DialogItemType::Icon:
			return "icon";
		case guest::DialogItemType::Picture:
			return "picture";
		case guest::DialogItemType::UserItem:
			return "user";
	}
	return "?";
}

void CmdDialog(Debugger &dbg, const std::vector<Token> &args)
{
	if (!NoMoreArgs(dbg, args, 0)) return;
	auto dlg = guest::readFrontDialog();
	if (!dlg)
	{
		dbg.io().write("Front window is not a dialog (or no windows open)\n");
		return;
	}

	dbg.io().write("Dialog @ $%08X  origin=(%d,%d)  portRect=(%d,%d,%d,%d)  default=%d\n",
				   dlg->windowPtr, dlg->origin.h, dlg->origin.v, dlg->portRect.top,
				   dlg->portRect.left, dlg->portRect.bottom, dlg->portRect.right, dlg->defaultItem);
	dbg.io().write("  %zu items:\n", dlg->items.size());

	for (const auto &item : dlg->items)
	{
		dbg.io().write("  #%d  %-8s  %s  (%d,%d,%d,%d)", item.index, itemTypeName(item.type),
					   item.enabled ? "en" : "DIS", item.bounds.top, item.bounds.left,
					   item.bounds.bottom, item.bounds.right);
		if (!item.text.empty()) dbg.io().write("  \"%s\"", item.text.c_str());
		dbg.io().write("\n");
	}
}
