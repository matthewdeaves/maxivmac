/*
	debugger.cpp — Debugger singleton, state machine, and command loop
*/

#include "core/exit_status.h"
#include "cpu/debug_read.h"
#include "core/extn_extfs.h"
#include "debugger/script_error.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "debugger/cmd_script.h"
#include "debugger/symbols.h"
#include "debugger/expr.h"
#include "debugger/script_suspend.h"
#include "debugger/settings.h"

#include "core/machine.h"
#include "core/ict_scheduler.h"
#include "cpu/m68k.h"
#include "cpu/trap_counter.h"
#include "cpu/trap_tracer.h"
#include "cpu/disasm.h"

#include <algorithm>
#include <bitset>
#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <utility>
#include <fstream>
#include <unordered_map>

/* ── Forward declarations for command handlers ──────── */

const char *InfoHelp(); // cmd_info.cpp
void CmdRun(Debugger &dbg, const std::vector<Token> &args);
void CmdContinue(Debugger &dbg, const std::vector<Token> &args);
void CmdStep(Debugger &dbg, const std::vector<Token> &args);
void CmdStepi(Debugger &dbg, const std::vector<Token> &args);
void CmdNext(Debugger &dbg, const std::vector<Token> &args);
void CmdFinish(Debugger &dbg, const std::vector<Token> &args);
void CmdUntil(Debugger &dbg, const std::vector<Token> &args);
void CmdBreak(Debugger &dbg, const std::vector<Token> &args);
void CmdTbreak(Debugger &dbg, const std::vector<Token> &args);
void CmdDelete(Debugger &dbg, const std::vector<Token> &args);
void CmdDisable(Debugger &dbg, const std::vector<Token> &args);
void CmdEnable(Debugger &dbg, const std::vector<Token> &args);
void CmdWatch(Debugger &dbg, const std::vector<Token> &args);
void CmdRwatch(Debugger &dbg, const std::vector<Token> &args);
void CmdAwatch(Debugger &dbg, const std::vector<Token> &args);
void CmdCommands(Debugger &dbg, const std::vector<Token> &args);
void CmdIgnore(Debugger &dbg, const std::vector<Token> &args);
void CmdExamine(Debugger &dbg, const std::vector<Token> &args);
void CmdPrint(Debugger &dbg, const std::vector<Token> &args);
void CmdSet(Debugger &dbg, const std::vector<Token> &args);
void CmdShow(Debugger &dbg, const std::vector<Token> &args);
void CmdFind(Debugger &dbg, const std::vector<Token> &args);
void CmdDisas(Debugger &dbg, const std::vector<Token> &args);
void CmdTrace(Debugger &dbg, const std::vector<Token> &args);
void CmdInfo(Debugger &dbg, const std::vector<Token> &args);
void CmdLog(Debugger &dbg, const std::vector<Token> &args);
void CmdDiag(Debugger &dbg, const std::vector<Token> &args);
void CmdBacktrace(Debugger &dbg, const std::vector<Token> &args);
void CmdHelp(Debugger &dbg, const std::vector<Token> &args);
void CmdQuit(Debugger &dbg, const std::vector<Token> &args);
void CmdExit(Debugger &dbg, const std::vector<Token> &args);
void CmdSource(Debugger &dbg, const std::vector<Token> &args);
void CmdDrive(Debugger &dbg, const std::vector<Token> &args);
void CmdShowtext(Debugger &dbg, const std::vector<Token> &args);
void CmdScreenshot(Debugger &dbg, const std::vector<Token> &args);
void CmdWait(Debugger &dbg, const std::vector<Token> &args);
void CmdFail(Debugger &dbg, const std::vector<Token> &args);
void CmdTimeout(Debugger &dbg, const std::vector<Token> &args);
void CmdClear(Debugger &dbg, const std::vector<Token> &args);
void CmdExpect(Debugger &dbg, const std::vector<Token> &args);
void CmdIf(Debugger &dbg, const std::vector<Token> &args);
void CmdOn(Debugger &dbg, const std::vector<Token> &args);
void CmdDrag(Debugger &dbg, const std::vector<Token> &args);
void CmdMove(Debugger &dbg, const std::vector<Token> &args);
void CmdMouseDown(Debugger &dbg, const std::vector<Token> &args);
void CmdMouseUp(Debugger &dbg, const std::vector<Token> &args);
void CmdType(Debugger &dbg, const std::vector<Token> &args);
void CmdKey(Debugger &dbg, const std::vector<Token> &args);
void CmdClearKeys(Debugger &dbg, const std::vector<Token> &args);
void CmdLaunch(Debugger &dbg, const std::vector<Token> &args);
void CmdExitToShell(Debugger &dbg, const std::vector<Token> &args);
void CmdShutdown(Debugger &dbg, const std::vector<Token> &args);
void CmdClick(Debugger &dbg, const std::vector<Token> &args);
void CmdDialog(Debugger &dbg, const std::vector<Token> &args);

static void CmdDebugger(Debugger &dbg, const std::vector<Token> &args)
{
	if (!NoMoreArgs(dbg, args, 0)) return;
	dbg.io().write("[script break — type 'continue' to resume]\n");
	dbg.breakIntoPrompt();
}

/* The help texts that name a default take it from the constant. */
static const std::string kRecentDefault = std::to_string(kDefaultRecentSeconds) + "s";
static const std::string kWaitHelp =
	"wait text \"pattern\" [timeout] [recent [window]]\n"
	"  Resume until text appears (script suspends).\n"
	"  'recent' also accepts text drawn within the last <window> (default " + kRecentDefault +
	") of emulated time.\n"
	"wait screen \"ref.png\" [timeout] [pct]\n  Resume until screen matches reference.\n"
	"wait for <duration>\n  Resume for a fixed amount of emulated time (5s, 500ms, raw units).\n"
	"wait off [timeout]\n  Resume until guest power-off.\n"
	"wait <addr|symbol> [timeout]\n  Resume until address is reached.\n"
	"wait trap <name> [timeout]\n  Resume until trap fires.\n"
	"  Timeout accepts: 5s, 500ms (emulated time: at the default 16x speed the guest sees\n"
	"  1/16 of it), 2t (guest ticks), 1M, 100k, raw scheduler units, off.\n"
	"  Default: 'set default-timeout', " + std::to_string(kDefaultScriptTimeoutTicks / 60) +
	" s of guest time. An unattended script exits with status 4 on a timeout.\n";
static const std::string kIfHelp =
	"if text \"pattern\" [recent [window]] then <command> [else <command>]\n"
	"  Look at the text the guest drew in the last <window> (default " + kRecentDefault +
	") and run the\n"
	"  'then' command if it is there, else the 'else' command (if any).  The command may\n"
	"  be a wait; the rest of the script resumes after it.  One level: no nested else.\n";
static const std::string kLaunchHelp =
	"launch \"path\" [timeout]\n"
	"  Launch through the maxivmac INIT and wait until the program runs\n"
	"  (default: " + std::to_string(kDefaultLaunchTicks / 60) +
	"s of guest time); if it does not, the script fails.\n";

/* ── Command table ──────────────────────────────────── */

static CmdEntry s_commands[] = {
	{"run", "r", CmdRun, "Start/resume execution",
	 "run\n  Start execution from current PC.  Same as 'continue' if already started.\n",
	 "Execution"},
	{"continue", "c", CmdContinue, "Continue execution",
	 "continue\n  Resume execution until next breakpoint or Ctrl-C.\n",
	 "Execution"},
	{"step", "s", CmdStep, "Step N source-level instructions",
	 "step [N]\n  Execute N instructions (default 1), stepping into calls.\n",
	 "Execution"},
	{"stepi", "si", CmdStepi, "Step one machine instruction",
	 "stepi [N]\n  Execute N machine instructions (default 1).\n",
	 "Execution"},
	{"next", "n", CmdNext, "Step over calls",
	 "next [N]\n  Execute N instructions, stepping over JSR/BSR/A-line traps.\n",
	 "Execution"},
	{"finish", "fin", CmdFinish, "Run until current function/trap returns",
	 "finish\n  Run until the current frame returns (SP >= saved SP and RTS/RTE/RTD).\n"
	 "  Works with A-line trap calls: stops when the trap handler returns to caller.\n",
	 "Execution"},
	{"until", "u", CmdUntil, "Run until address",
	 "until <addr>\n  Run until PC reaches <addr>.\n",
	 "Execution"},
	{"break", "b", CmdBreak, "Set breakpoint",
	 "break <location> [if <cond>]\n  Set a breakpoint at address, trap name, or global name.\n"
	 "  Optional 'if <cond>' adds a condition evaluated on hit.\n",
	 "Breakpoints"},
	{"tbreak", "tb", CmdTbreak, "Set temporary breakpoint",
	 "tbreak <location> [if <cond>]\n  Set a one-shot breakpoint (deleted after first hit).\n",
	 "Breakpoints"},
	{"delete", "d", CmdDelete, "Delete breakpoint/watchpoint",
	 "delete [id]\n  Delete breakpoint/watchpoint by ID.  No args = delete all.\n",
	 "Breakpoints"},
	{"disable", "", CmdDisable, "Disable breakpoint/watchpoint",
	 "disable <id>\n  Disable breakpoint or watchpoint without removing it.\n",
	 "Breakpoints"},
	{"enable", "", CmdEnable, "Enable breakpoint/watchpoint",
	 "enable <id>\n  Re-enable a disabled breakpoint or watchpoint.\n",
	 "Breakpoints"},
	{"watch", "", CmdWatch, "Set write watchpoint",
	 "watch <addr> [len] [if val <op> <value>]\n  Break on write to address range.\n",
	 "Breakpoints"},
	{"rwatch", "", CmdRwatch, "Set read watchpoint",
	 "rwatch <addr> [len] [if val <op> <value>]\n  Break on read from address range.\n",
	 "Breakpoints"},
	{"awatch", "", CmdAwatch, "Set access watchpoint",
	 "awatch <addr> [len] [if val <op> <value>]\n  Break on read or write to address range.\n",
	 "Breakpoints"},
	{"commands", "", CmdCommands, "Set auto-execute commands on breakpoint",
	 "commands <id>\n  Enter commands to execute when breakpoint <id> fires.\n"
	 "  Type 'end' to finish.  Use 'continue' to auto-resume.\n",
	 "Breakpoints"},
	{"ignore", "", CmdIgnore, "Skip next N breakpoint hits",
	 "ignore <id> <count>\n  Skip the next <count> hits of breakpoint <id>.\n",
	 "Breakpoints"},
	{"x", "", CmdExamine, "Examine memory",
	 "x[/FMT] <addr>\n  FMT = [count][size][format]\n"
	 "  size: b(byte) w(word) l(long)  format: x(hex) d(dec) s(string) i(insn)\n",
	 "Memory"},
	{"print", "p", CmdPrint, "Evaluate and print expression",
	 "print <expr>\n  Evaluate expression and print result as hex.\n",
	 "Memory"},
	{"set", "", CmdSet, "Set register, memory, or setting",
	 "set <target> = <value>\n  target: *<addr>[.b/.w/.l], memory.  Registers cannot be written.\n"
	 "set <setting> <value>\n  Set a debugger setting (e.g. set confirm on).\n",
	 "Memory"},
	{"show", "", CmdShow, "Show debugger settings",
	 "show [<name>]\n  Show one or all debugger settings.\n",
	 "Information"},
	{"find", "", CmdFind, "Search memory",
	 "find <start> <end> <pattern>\n  Search memory for hex bytes, wildcards, or \"string\".\n",
	 "Memory"},
	{"disas", "", CmdDisas, "Disassemble address range",
	 "disas <start> [<end> | +<len>]\n  Disassemble instructions in range.\n"
	 "  Default range: 64 bytes from start.\n",
	 "Memory"},
	{"trace", "", CmdTrace, "Control tracing",
	 "trace <traps|insn|io> <on|off|names...>\n  Enable/disable trace output.\n",
	 "Tracing"},
	{"diag", "", CmdDiag, "Control diagnostic traces",
	 "diag [<subsystem> <on|off>]\n  Toggle subsystem traces. 'diag' lists all.\n"
	 "  diag all on/off — toggle everything.\n",
	 "Tracing"},
	{"info", "i", CmdInfo, "Show info about debugger state",
	 InfoHelp(),
	 "Information"},
	{"log", "", CmdLog, "Show guest log / log to file / print a message",
	 "log \"message\"\n  Print the message with the emulated time, e.g. '[   23.456s] message'.\n"
	 "  (A quoted first argument is a message; scripts use it to annotate their output.)\n"
	 "log [N]\n  Show last N guest log lines (default 20).\n"
	 "log grep <pattern>\n  Show guest log lines matching pattern.\n"
	 "log file <path>\n  Mirror all debugger output to <path> (append mode).\n"
	 "log file off\n  Stop logging to file.\n"
	 "log file\n  Show current log file status.\n",
	 "Information", true},
	{"backtrace", "bt", CmdBacktrace, "Heuristic stack backtrace",
	 "backtrace\n  Scan stack for return addresses (heuristic, best-effort).\n",
	 "Information"},
	{"help", "h", CmdHelp, "Show help",
	 "help [command]\n  Show command list or detailed help for a command.\n",
	 "Other"},
	{"source", "so", CmdSource, "Execute commands from a file",
	 "source <path>\n  Read and execute debugger commands from a file.\n",
	 "Scripting"},
	{"quit", "q", CmdQuit, "Quit emulator",
	 "quit\n  Exit the emulator immediately.\n",
	 "Other"},
	{"exit", "", CmdExit, "Exit with optional code",
	 "exit [code]\n  Exit the emulator with the given exit code (default 0).\n",
	 "Scripting", true},
	{"drive", "dr", CmdDrive, "Mount/unmount shared drives",
	 "drive mount <path>\n  Mount a host directory as a new shared drive.\n"
	 "drive unmount <slot>\n  Unmount and release shared drive by slot number.\n"
	 "drive list\n  Show all mounted shared drives.\n",
	 "Guest"},
	{"showtext", "", CmdShowtext, "Toggle text capture display",
	 "showtext [on|off]\n  Show/hide text captured from guest DrawString/ParamText calls.\n",
	 "Guest", true},
	{"screenshot", "", CmdScreenshot, "Save framebuffer to PNG",
	 "screenshot <filename>\n  Save the current framebuffer to a PNG file.\n",
	 "Guest", true},
	{"wait", "", CmdWait, "Wait for condition",
	 kWaitHelp.c_str(),
	 "Scripting"},
	{"expect", "", CmdExpect, "Wait, failing with a report if it does not happen",
	 "expect text \"pattern\" [timeout] [recent [window]]\n"
	 "expect screen \"ref.png\" [timeout] [pct]\n"
	 "  Like 'wait', but when the timeout expires print 'EXPECT FAILED', the script\n"
	 "  file:line and the text the guest drew last, save timeout-screenshot.png and exit 1.\n",
	 "Scripting"},
	{"if", "", CmdIf, "Run a command depending on recently drawn text",
	 kIfHelp.c_str(),
	 "Scripting"},
	{"on", "", CmdOn, "Run a command whenever text is drawn",
	 "", // made from this table, below
	 "Scripting"},
	{"clear", "", CmdClear, "Forget recently drawn text",
	 "clear text\n  Empty the buffer of recently drawn text, so 'wait text ... recent' only sees\n"
	 "  text drawn from now on.\n",
	 "Scripting", true},
	{"timeout", "", CmdTimeout, "Old spelling of 'set default-timeout'",
	 "timeout <duration>\n"
	 "  Same as 'set default-timeout'. Accepts 5s, 500ms, 1M, 100k, off, or raw\n"
	 "  scheduler units (1/64 CPU cycle; 501,350,400 per emulated second on a Plus).\n",
	 "Old spelling" /* not a heading of `help`, so not listed there */},
	{"fail", "", CmdFail, "Abort with error",
	 "fail [\"message\"]\n  Print error, save screenshot, exit with code 1.\n",
	 "Scripting", true},
	{"type", "", CmdType, "Inject text as keystrokes",
	 "type \"text\"\n  Convert text to Mac key events and inject into event queue.\n",
	 "Guest", true},
	{"key", "", CmdKey, "Inject a key press",
	 "key <keyspec> [hold <duration>]\n"
	 "  Press one key (e.g. cmd-S, return, cmd-shift-N).  Without hold it\n"
	 "  stays down for two of the guest's ticks.\n",
	 "Guest", true},
	{"clearkeys", "", CmdClearKeys, "Clear pending key events",
	 "clearkeys\n  Remove all pending future key events from the queue.\n",
	 "Guest", true},
	{"launch", "", CmdLaunch, "Launch app via INIT",
	 kLaunchHelp.c_str(),
	 "Guest", true},
	{"exittoshell", "", CmdExitToShell, "Quit current app via INIT",
	 "exittoshell\n  Queue an ExitToShell command for the maxivmac INIT.\n",
	 "Guest", true},
	{"shutdown", "", CmdShutdown, "Shut down guest via INIT",
	 "shutdown\n  Queue a shutdown command for the maxivmac INIT.\n",
	 "Guest", true},
	{"click", "", CmdClick, "Click at coords or dialog button",
	 "click button \"title\"\n  Click a dialog button by title.\n"
	 "click <x> <y>\n  Quick click at screen coordinates (button held about 4 guest ticks).\n"
	 "click <x> <y> hold <duration>\n  Press, hold for <duration> (at least 83ms), release.\n"
	 "To press, move and release, use drag.\n"
	 "  Gestures are queued; use 'wait for' to let them play out.\n",
	 "Guest", true},
	{"drag", "", CmdDrag, "Press, glide, release",
	 "drag <x1> <y1> <x2> <y2> [hold <duration>]\n"
	 "  Press at (x1,y1), glide to (x2,y2) in 10 steps\n"
	 "  (1 s total), dwell <duration> (default 300ms), release. For pull-down menus.\n",
	 "Guest", true},
	{"move", "", CmdMove, "Move the pointer",
	 "move <x> <y>\n  Move the emulated pointer.\n",
	 "Guest", true},
	{"mousedown", "", CmdMouseDown, "Press the mouse button",
	 "mousedown [<x> <y>]\n  Press the button, optionally after moving to (x,y).\n",
	 "Guest", true},
	{"mouseup", "", CmdMouseUp, "Release the mouse button",
	 "mouseup\n  Release the button. Queued after earlier mouse gestures.\n",
	 "Guest", true},
	{"dialog", "", CmdDialog, "Dump front dialog structure",
	 "dialog\n  Show all items in the front dialog window.\n",
	 "Guest"},
	{"debugger", "", CmdDebugger, "Break from script to interactive prompt",
	 "debugger\n  Pause script execution and drop to the interactive debugger.\n"
	 "  The remaining script lines are saved; type 'continue' to resume.\n"
	 "  Input ending here with lines left to run ends the run with status 1.\n",
	 "Scripting"},
};

static constexpr int kNumCommands = sizeof(s_commands) / sizeof(s_commands[0]);

static const std::string kOnHelp =
	"on text \"pattern\" [once] do <command>\n"
	"  Whenever the guest draws text containing the pattern run <command>, one of\n  " +
	HandlerCommandNames(s_commands, kNumCommands) +
	"\n  (nothing that waits).  'once' removes the handler after it first fires.\n"
	"on list\n  Show the handlers.\non clear\n  Remove them all.\n";
[[maybe_unused]] static const bool s_onHelpSet = []
{
	for (auto &entry : s_commands)
		if (entry.name == "on") entry.helpFull = kOnHelp;
	return true;
}();

/* ── SIGINT handling ────────────────────────────────── */

static volatile sig_atomic_t s_interrupted = 0;

static void SignalHandler(int)
{
	s_interrupted = 1;
}

/* ── Debugger::Impl ─────────────────────────────────── */

enum class DbgState
{
	Stopped,
	Running,
	Stepping
};

struct Debugger::Impl
{
	DbgState state = DbgState::Stopped;
	uint32_t stepsRemaining = 0;

	/* Next/finish/until state */
	bool finishing = false;
	uint32_t finishSP = 0;
	bool nexting = false;
	uint32_t nextSP = 0;
	uint32_t nextRemaining = 0; /* steps remaining after a next-over-call */
	uint32_t untilAddr = 0;

	/* Breakpoints */
	uint32_t nextBpId = 1;
	std::vector<Debugger::Breakpoint> breakpoints;
	std::vector<Debugger::Watchpoint> watchpoints;

	/* Instruction-count breakpoint (0 = disabled) */
	uint32_t insnBreakId = 0;
	InstructionCount insnBreakCount = 0;
	bool insnBreakScriptOwned = false;

	/* Cycle-count breakpoint (0 = disabled) */
	uint32_t cycleBreakId = 0;
	ScaledCycleCount cycleBreakCount = 0;
	bool cycleBreakScriptOwned = false;

	/* Trace flags */
	bool trTraps = false;
	bool trInsn = false;
	bool trIO = false;
	std::bitset<65536> trapFilter;

	/* Last command (for empty-line repeat) */
	std::string lastLine;

	/* Pending script (scripting suspension/resumption) */
	PendingScript pendingScript;
	/* a breakpoint's commands still to run when the step or finish is done */
	std::vector<ScriptLine> heldCommands;
	std::vector<ScriptLine> *activeLines = nullptr; /* lines of the loop now running */
	size_t activeIndex = 0;							/* the line being executed in it */
	ScriptLine activeLine;							/* copy of that line (handlers may splice) */
	bool inScriptLine = false;
	bool scriptBreak = false;
	bool resumeAfterExec = false; /* a script line is stepping */
	bool scriptMode = false;
	bool brokeFromScript = false; // a script line said `debugger`

	/* I/O transport */
	std::unique_ptr<DbgIO> io;
	bool clientConnected = false;
};

/* ── Singleton ──────────────────────────────────────── */

bool g_debuggerActive = false;
bool g_watchpointActive = false;
static Debugger *s_instance = nullptr;

void dbg_printf(const char *fmt, ...)
{
	std::va_list ap;
	va_start(ap, fmt);
	if (s_instance)
		s_instance->io().vwrite(fmt, ap);
	else
		std::vprintf(fmt, ap);
	va_end(ap);
}

Debugger::Debugger()
{
	impl_ = new Impl();
}

Debugger *Debugger::instance()
{
	return s_instance;
}

void Debugger::create()
{
	create(nullptr);
}

void Debugger::create(DbgIO *io)
{
	if (s_instance) return;
	s_instance = new Debugger();

	if (io)
		s_instance->impl_->io.reset(io);
	else
		s_instance->impl_->io = CreateStdioIO();

	SymbolsInit();
	SettingsInit();

	std::signal(SIGINT, SignalHandler);

	auto &out = *s_instance->impl_->io;
	out.write("maxivmac debugger — type 'help' for commands\n");
}

/* ── I/O accessor ───────────────────────────────────── */

DbgIO &Debugger::io()
{
	return *impl_->io;
}

/* ── State queries ──────────────────────────────────── */

bool Debugger::isRunning() const
{
	return impl_->state == DbgState::Running;
}

bool Debugger::isStopped() const
{
	return impl_->state == DbgState::Stopped;
}

void Debugger::stop(std::string_view reason)
{
	impl_->state = DbgState::Stopped;
	impl_->finishing = false;
	impl_->nexting = false;
	impl_->nextRemaining = 0;
	impl_->untilAddr = 0;
	if (!reason.empty())
		impl_->io->write("[%.*s]\n", static_cast<int>(reason.size()), reason.data());
}

void Debugger::requestScriptBreak()
{
	impl_->scriptBreak = true;
}

void Debugger::setScriptMode(bool on)
{
	impl_->scriptMode = on;
}

void Debugger::breakIntoPrompt()
{
	/* What is left of the script is still owed: scriptUnfinished() */
	if (impl_->inScriptLine) impl_->brokeFromScript = true;
	setScriptMode(false); // override auto-exit
	requestScriptBreak();
}

bool Debugger::scriptMode() const
{
	return impl_->scriptMode;
}

bool Debugger::hasPendingScript() const
{
	return !impl_->pendingScript.exhausted();
}

int Debugger::pendingScriptLinesRemaining() const
{
	if (impl_->pendingScript.exhausted()) return 0;
	return static_cast<int>(impl_->pendingScript.lines.size()) - impl_->pendingScript.nextLine;
}

void Debugger::setRunning()
{
	impl_->state = DbgState::Running;
}

void Debugger::setStepping(uint32_t n)
{
	impl_->resumeAfterExec = impl_->inScriptLine;
	impl_->stepsRemaining = n;
	impl_->state = DbgState::Stepping;
}

void Debugger::setFinishing(uint32_t savedSP)
{
	impl_->resumeAfterExec = impl_->inScriptLine;
	impl_->finishing = true;
	impl_->finishSP = savedSP;
	impl_->state = DbgState::Running;
}

void Debugger::setNexting(uint32_t savedSP, uint32_t count)
{
	impl_->resumeAfterExec = impl_->inScriptLine;
	impl_->nexting = true;
	impl_->nextSP = savedSP;
	impl_->nextRemaining = count;
	impl_->state = DbgState::Running;
}

void Debugger::setUntil(uint32_t addr)
{
	impl_->resumeAfterExec = impl_->inScriptLine;
	impl_->untilAddr = addr;
	impl_->state = DbgState::Running;
}

uint32_t Debugger::setInsnBreak(InstructionCount insnNumber, bool scriptOwned)
{
	impl_->insnBreakId = impl_->nextBpId++;
	impl_->insnBreakCount = insnNumber;
	impl_->insnBreakScriptOwned = scriptOwned;
	return impl_->insnBreakId;
}

uint32_t Debugger::insnBreakId() const
{
	return impl_->insnBreakId;
}
InstructionCount Debugger::insnBreakCount() const
{
	return impl_->insnBreakCount;
}

uint32_t Debugger::setCycleBreak(ScaledCycleCount cycleNumber, bool scriptOwned)
{
	impl_->cycleBreakId = impl_->nextBpId++;
	impl_->cycleBreakCount = cycleNumber;
	impl_->cycleBreakScriptOwned = scriptOwned;
	return impl_->cycleBreakId;
}

uint32_t Debugger::cycleBreakId() const
{
	return impl_->cycleBreakId;
}
ScaledCycleCount Debugger::cycleBreakCount() const
{
	return impl_->cycleBreakCount;
}

/* ── Breakpoint/watchpoint management ───────────────── */

static void RecalcWatchpointFlag(const std::vector<Debugger::Watchpoint> &watchpoints)
{
	bool any = false;
	for (auto &wp : watchpoints)
		if (wp.enabled)
		{
			any = true;
			break;
		}
	g_watchpointActive = any;
	if (any) m68k_InvalidateMATC();
}

uint32_t Debugger::addBreakpoint(uint32_t addr, uint16_t trapWord, const std::string &condition)
{
	return addBreakpoint(addr, trapWord, 0, condition);
}

uint32_t Debugger::addBreakpoint(uint32_t addr, uint16_t trapWord, uint16_t subtrapSelector,
								 const std::string &condition)
{
	Breakpoint bp;
	bp.id = impl_->nextBpId++;
	bp.enabled = true;
	bp.address = addr;
	bp.trapWord = trapWord;
	bp.subtrapSelector = subtrapSelector;
	bp.condition = condition;
	bp.kind = (addr != 0) ? Breakpoint::Kind::Address : Breakpoint::Kind::Trap;
	impl_->breakpoints.push_back(std::move(bp));
	return impl_->breakpoints.back().id;
}

uint32_t Debugger::addBreakpoint(Breakpoint bp)
{
	bp.id = impl_->nextBpId++;
	impl_->breakpoints.push_back(std::move(bp));
	return impl_->breakpoints.back().id;
}

uint32_t Debugger::addWatchpoint(uint32_t addr, uint32_t len, char mode, bool hasValCond,
								 uint8_t valCondOp, uint32_t valCondValue)
{
	Watchpoint wp;
	wp.id = impl_->nextBpId++;
	wp.enabled = true;
	wp.address = addr;
	wp.length = len;
	wp.mode = mode;
	wp.hasValCond = hasValCond;
	wp.valCondOp = valCondOp;
	wp.valCondValue = valCondValue;
	impl_->watchpoints.push_back(std::move(wp));
	RecalcWatchpointFlag(impl_->watchpoints);
	return impl_->watchpoints.back().id;
}

bool Debugger::deleteById(uint32_t id)
{
	if (impl_->insnBreakId == id && impl_->insnBreakCount != 0)
	{
		impl_->insnBreakId = 0;
		impl_->insnBreakCount = 0;
		impl_->insnBreakScriptOwned = false;
		return true;
	}
	if (impl_->cycleBreakId == id && impl_->cycleBreakCount != 0)
	{
		impl_->cycleBreakId = 0;
		impl_->cycleBreakCount = 0;
		impl_->cycleBreakScriptOwned = false;
		return true;
	}
	for (auto it = impl_->breakpoints.begin(); it != impl_->breakpoints.end(); ++it)
	{
		if (it->id == id)
		{
			impl_->breakpoints.erase(it);
			return true;
		}
	}
	for (auto it = impl_->watchpoints.begin(); it != impl_->watchpoints.end(); ++it)
	{
		if (it->id == id)
		{
			impl_->watchpoints.erase(it);
			RecalcWatchpointFlag(impl_->watchpoints);
			return true;
		}
	}
	return false;
}

bool Debugger::enableById(uint32_t id, bool enable)
{
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.id == id)
		{
			bp.enabled = enable;
			return true;
		}
	}
	for (auto &wp : impl_->watchpoints)
	{
		if (wp.id == id)
		{
			wp.enabled = enable;
			RecalcWatchpointFlag(impl_->watchpoints);
			return true;
		}
	}
	return false;
}

const Debugger::Breakpoint *Debugger::lookupByAddr(uint32_t addr) const
{
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.enabled && bp.address == addr && bp.address != 0) return &bp;
	}
	return nullptr;
}

const Debugger::Breakpoint *Debugger::lookupByTrap(uint16_t trapWord) const
{
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.enabled && bp.trapWord == trapWord && bp.trapWord != 0 && bp.subtrapSelector == 0)
			return &bp;
	}
	return nullptr;
}

const Debugger::Breakpoint *Debugger::lookupBySubtrap(uint16_t trapWord, uint16_t selector) const
{
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.enabled && bp.trapWord == trapWord && bp.subtrapSelector == selector &&
			bp.subtrapSelector != 0)
			return &bp;
	}
	return nullptr;
}

const std::vector<Debugger::Breakpoint> &Debugger::breakpoints() const
{
	return impl_->breakpoints;
}

std::vector<Debugger::Breakpoint> &Debugger::breakpoints()
{
	return impl_->breakpoints;
}

const std::vector<Debugger::Watchpoint> &Debugger::watchpoints() const
{
	return impl_->watchpoints;
}

/* ── Trace flags ────────────────────────────────────── */

bool Debugger::traceTraps() const
{
	return impl_->trTraps;
}
bool Debugger::traceInsn() const
{
	return impl_->trInsn;
}
bool Debugger::traceIO() const
{
	return impl_->trIO;
}

void Debugger::setTraceTraps(bool on)
{
	impl_->trTraps = on;
	g_tracer.setIO(on ? impl_->io.get() : nullptr);
	g_tracer.enable(on);
}

void Debugger::setTraceInsn(bool on)
{
	impl_->trInsn = on;
}
void Debugger::setTraceIO(bool on)
{
	impl_->trIO = on;
}

bool Debugger::trapInFilter(uint16_t tw) const
{
	return impl_->trapFilter.test(tw);
}

void Debugger::addTrap(uint16_t tw)
{
	impl_->trapFilter.set(tw);
	g_tracer.addTrap(tw);
}

void Debugger::removeTrap(uint16_t tw)
{
	impl_->trapFilter.reset(tw);
	g_tracer.removeTrap(tw);
}

void Debugger::addAllTraps()
{
	impl_->trapFilter.set();
	g_tracer.addAllTraps();
}

void Debugger::removeAllTraps()
{
	impl_->trapFilter.reset();
	g_tracer.removeAllTraps();
}

void Debugger::addSubtrap(uint16_t trapWord, uint16_t selector)
{
	impl_->trapFilter.set(trapWord);
	g_tracer.addSubtrap(trapWord, selector);
}

void Debugger::removeSubtrap(uint16_t trapWord, uint16_t selector)
{
	g_tracer.removeSubtrap(trapWord, selector);
}

std::vector<uint16_t> Debugger::trapsEnabled() const
{
	std::vector<uint16_t> result;
	for (int i = 0, n = trap_dict_size(); i < n; ++i)
	{
		uint16_t tw = trap_dict_entry(i).trapWord;
		if (impl_->trapFilter.test(tw)) result.push_back(tw);
	}
	return result;
}

std::vector<uint16_t> Debugger::trapsDisabled() const
{
	std::vector<uint16_t> result;
	for (int i = 0, n = trap_dict_size(); i < n; ++i)
	{
		uint16_t tw = trap_dict_entry(i).trapWord;
		if (!impl_->trapFilter.test(tw)) result.push_back(tw);
	}
	return result;
}

/* ── Command table access ───────────────────────────── */

CmdEntry *Debugger::commandTable()
{
	return s_commands;
}

int Debugger::commandTableSize() const
{
	return kNumCommands;
}

/* ── Command execution for breakpoint auto-commands ─── */

bool Debugger::runBreakpointCommands(std::vector<ScriptLine> lines)
{
	/* with the guest stopped and a waiting script left as it is */
	PendingScript waiting = std::exchange(impl_->pendingScript, {});
	const bool stepping = std::exchange(impl_->resumeAfterExec, false);
	executeScript(std::move(lines));

	auto &rest = impl_->pendingScript;
	if (!rest.exhausted())
	{
		if (impl_->resumeAfterExec)
			impl_->heldCommands.assign(rest.lines.begin() + rest.nextLine, rest.lines.end());
		else /* `continue` and `run` have no end to take the rest up at */
			ScriptError(*this, "Error: nothing may follow 'continue' or 'run' in a "
							   "breakpoint's commands; '%s' is not run",
						rest.lines[static_cast<size_t>(rest.nextLine)].text.c_str());
	}
	impl_->pendingScript = std::move(waiting);
	impl_->resumeAfterExec = stepping;
	return impl_->state != DbgState::Stopped;
}

bool Debugger::fireBreakpoint(const Breakpoint &bp)
{
	// taken first: the commands may delete the breakpoint
	const bool temporary = bp.temporary, scriptOwned = bp.scriptOwned;
	const uint32_t id = bp.id;
	const std::vector<std::string> cmds = bp.commands;

	stop("");
	bool resumed = false;
	if (!impl_->heldCommands.empty())
	{
		impl_->io->write("[another breakpoint: the rest of the earlier one's commands is "
						 "dropped]\n");
		impl_->heldCommands.clear();
	}
	if (!cmds.empty())
	{
		std::vector<ScriptLine> lines;
		lines.reserve(cmds.size());
		for (const auto &c : cmds) lines.push_back({c, std::string(), 0});
		resumed = runBreakpointCommands(std::move(lines));
	}

	if (temporary) deleteById(id);
	return resumed || (scriptOwned && tryResumeScript(nullptr));
}

bool Debugger::spliceScript(std::vector<ScriptLine> &lines)
{
	if (!impl_->activeLines) return false;
	auto &v = *impl_->activeLines;
	v.insert(v.begin() + static_cast<std::ptrdiff_t>(impl_->activeIndex + 1),
			 std::make_move_iterator(lines.begin()), std::make_move_iterator(lines.end()));
	return true;
}

const ScriptLine *Debugger::currentScriptLine() const
{
	return impl_->inScriptLine ? &impl_->activeLine : nullptr;
}

/* Remember the enclosing run (a breakpoint's commands can fire while a script
   line is executing) and restore it however this one ends. */
struct Debugger::RunScope
{
	Impl *impl;
	std::vector<ScriptLine> *lines;
	size_t index;
	ScriptLine line;
	bool in;
	explicit RunScope(Impl *i)
		: impl(i), lines(i->activeLines), index(i->activeIndex), line(i->activeLine),
		  in(i->inScriptLine)
	{
	}
	~RunScope()
	{
		impl->activeLines = lines;
		impl->activeIndex = index;
		impl->activeLine = line;
		impl->inScriptLine = in;
	}
};

/* False after reporting a quote that was opened and never closed. */
static bool ClosedQuotes(Debugger &dbg, const std::vector<Token> &tokens)
{
	for (const auto &t : tokens)
		if (t.unterminated)
		{
			ScriptError(dbg, "Error: the quote before '%s' is never closed", t.text.c_str());
			return false;
		}
	return true;
}

/* One typed or scripted line: runs its command and returns it.  `unknown` is
   set when the line names no command (DispatchCommand has said so). */
const CmdEntry *Debugger::runLine(std::string_view line, bool &unknown)
{
	auto tokens = Tokenize(line);
	if (tokens.empty() || tokens[0].isEnd() || !ClosedQuotes(*this, tokens)) return nullptr;
	const CmdEntry *entry =
		DispatchCommand(tokens[0].text, s_commands, kNumCommands, impl_->io.get());
	unknown = !entry;
	if (entry) entry->handler(*this, std::vector<Token>(tokens.begin() + 1, tokens.end()));
	return entry;
}

void Debugger::executeScript(std::vector<ScriptLine> cmds)
{
	RunScope scope(impl_);
	impl_->activeLines = &cmds;

	for (size_t i = 0; i < cmds.size(); ++i)
	{
		impl_->activeIndex = i;
		impl_->activeLine = cmds[i];
		impl_->inScriptLine = true;
		const std::string line = cmds[i].text;
		if (auto p = line.find_first_not_of(" \t"); p != std::string::npos && line[p] == '#')
			continue;

		bool unknown = false;
		impl_->resumeAfterExec = false; // set by a line that steps, however it is written
		if (runLine(line, unknown))
		{
			/* so that whoever reads a pipe sees each line's result as it comes */
			std::fflush(stdout);
			if (impl_->state != DbgState::Stopped || impl_->scriptBreak)
			{
				// Script suspended — save remaining lines for resumption
				// (a `source` inside this script has spliced its lines into
				// cmds, so they are part of the remainder)
				impl_->scriptBreak = false;
				impl_->pendingScript.lines = std::move(cmds);
				impl_->pendingScript.nextLine = static_cast<int>(i + 1);
				return;
			}
		}
		else if (unknown && impl_->scriptMode)
		{
			/* Unknown/ambiguous command (already reported by DispatchCommand):
			   an unattended script must not carry on and exit 0. */
			ScriptError(*this, "Error: cannot run script line: %s", line.c_str());
		}
	}
	impl_->inScriptLine = false;
	// All lines executed — clear any pending state
	impl_->pendingScript.clear();

	// Script-mode auto-exit: if no pending waits, exit cleanly
	if (impl_->scriptMode && impl_->state == DbgState::Stopped) completeScript();
}

/* The end of an unattended script: exit 0, unless something it asked the
   guest to do was never taken up. */
void Debugger::completeScript()
{
	if (ExtFS_GuestCmdPending())
		failUnfinishedScript("the guest never took the last launch, exittoshell or shutdown "
							 "(follow it with a wait; is the INIT installed?)");
	/* from an `on` handler, so no line of the script was waiting for it */
	for (const auto &bp : impl_->breakpoints)
		if (bp.kind == Breakpoint::Kind::Launch)
			failUnfinishedScript("a launched program had not yet appeared");
	impl_->io->write("[script completed]\n");
	EndRun(kExitOk);
}

/* Neither blank nor a comment */
static bool IsCommandLine(const std::string &text)
{
	const auto p = text.find_first_not_of(" \t\r");
	return p != std::string::npos && text[p] != '#';
}

bool Debugger::scriptUnfinished() const
{
	if (!impl_->scriptMode && !impl_->brokeFromScript) return false;
	const auto &ps = impl_->pendingScript;
	for (size_t i = static_cast<size_t>(ps.nextLine); i < ps.lines.size(); ++i)
		if (IsCommandLine(ps.lines[i].text)) return true;
	/* A wait for something still outstanding.  `wait for` is not in this
	   list: a guest that shuts down during a final pause is no failure. */
	for (const auto &bp : impl_->breakpoints)
		if (bp.scriptOwned) return true;
	return ExtFS_GuestCmdPending();
}

/* The wait it stood in, else the first line not run, else the guest command
   nobody took up. */
std::string Debugger::unfinishedAt() const
{
	for (const auto &bp : impl_->breakpoints)
		if (bp.scriptOwned) return bp.origin;
	const auto &ps = impl_->pendingScript;
	for (size_t i = static_cast<size_t>(ps.nextLine); i < ps.lines.size(); ++i)
		if (IsCommandLine(ps.lines[i].text)) return ScriptLineOrigin(ps.lines[i]);
	if (ExtFS_GuestCmdPending()) return ScriptGuestCmdOrigin();
	for (const auto &bp : impl_->breakpoints)
		if (bp.kind == Breakpoint::Kind::Launch) return bp.origin;
	// a final `wait for`, or a step: the line that was last started
	if (ps.nextLine > 0) return ScriptLineOrigin(ps.lines[static_cast<size_t>(ps.nextLine) - 1]);
	return {};
}

void Debugger::printUnfinished(const char *why)
{
	impl_->io->write("FAIL: script did not finish: %s\n", why);
	const std::string at = unfinishedAt();
	if (!at.empty()) ScriptPrintFailureContext(*this, at);
}

void Debugger::failUnfinishedScript(const char *why)
{
	printUnfinished(why);
	std::exit(kExitScriptFailed);
}

/* Runs what is left of the script that was waiting */
void Debugger::resumePendingScript()
{
	auto &ps = impl_->pendingScript;
	std::vector<ScriptLine> remaining(std::make_move_iterator(ps.lines.begin() + ps.nextLine),
									  std::make_move_iterator(ps.lines.end()));
	ps.clear();
	executeScript(std::move(remaining));
}

bool Debugger::tryResumeScript(const Breakpoint *firedBp)
{
	if (impl_->pendingScript.exhausted()) return false;

	// firedBp==nullptr means the caller already confirmed scriptOwned
	if (!firedBp || firedBp->scriptOwned)
	{
		// Condition met — resume the pending script from where it left off
		resumePendingScript();
		return (impl_->state != DbgState::Stopped);
	}
	// Non-scriptOwned breakpoint → drop to interactive prompt
	// (pending script remains for potential future resumption)
	return false;
}

/* A `step`, `next`, `finish` or `until` written in a script: the lines after
   it run when it is done (and an empty remainder ends the script).  One typed
   at the prompt stays at the prompt. */
bool Debugger::resumeAfterExecution()
{
	if (!impl_->heldCommands.empty() &&
		runBreakpointCommands(std::exchange(impl_->heldCommands, {})))
		return true;
	if (!std::exchange(impl_->resumeAfterExec, false)) return false;
	resumePendingScript();
	return impl_->state != DbgState::Stopped;
}

/* ── Source file ─────────────────────────────────────── */

static bool ReadScriptFile(Debugger &dbg, const std::string &path, std::vector<ScriptLine> &out,
						   int depth = 1)
{
	/* A directory opens, and reads as an empty script that succeeds */
	std::error_code ec;
	std::ifstream f(path);
	if (!f || std::filesystem::is_directory(path, ec))
	{
		dbg.io().write("source: cannot open '%s'\n", path.c_str());
		return false;
	}

	std::string text;
	int lineNo = 0;
	while (std::getline(f, text))
		out.push_back({text, path, ++lineNo, depth});
	if (f.bad())
	{
		dbg.io().write("source: cannot read '%s'\n", path.c_str());
		return false;
	}
	return true;
}

/* A file that sources itself would otherwise never end. */
static constexpr int kMaxSourceDepth = 16;

bool SourceFile(Debugger &dbg, std::string_view path)
{
	const ScriptLine *from = dbg.currentScriptLine();
	const int depth = from ? from->depth + 1 : 1;
	if (depth > kMaxSourceDepth)
	{
		dbg.io().write("source: %s:%d: files nested more than %d deep (does one source itself?)\n",
					   from->file.c_str(), from->line, kMaxSourceDepth);
		return false;
	}

	std::vector<ScriptLine> lines;
	if (!ReadScriptFile(dbg, std::string(path), lines, depth)) return false;

	/* Inside a running script the file's lines run in place, before the
	   lines that follow the `source`: a wait in the file suspends the whole
	   script and nothing after it is lost. */
	if (!dbg.spliceScript(lines)) dbg.executeScript(std::move(lines));
	return true;
}

bool SourceFiles(Debugger &dbg, const std::vector<std::string> &paths, std::string *badPath)
{
	std::vector<ScriptLine> lines;
	for (const auto &p : paths)
	{
		if (!ReadScriptFile(dbg, p, lines))
		{
			if (badPath) *badPath = p;
			return false;
		}
	}
	dbg.executeScript(std::move(lines));
	return true;
}

/* ── Build ExprContext from live CPU state ───────────── */

static ExprContext BuildExprContext()
{
	ExprContext ctx{};
	m68k_getRegs(ctx.dregs, ctx.aregs);
	ctx.pc = m68k_getPC_public();
	ctx.sr = m68k_getSR_public();
	ctx.readLong = [](uint32_t addr) -> uint32_t { return DbgLong(addr); };
	ctx.readWord = [](uint32_t addr) -> uint16_t { return DbgWord(addr); };
	ctx.readByte = [](uint32_t addr) -> uint8_t { return DbgByte(addr); };
	ctx.readable = DbgReadable;
	return ctx;
}

/* ── Command loop ───────────────────────────────────── */

void Debugger::commandLoop()
{
	char buf[1024];
	auto &out = *impl_->io;

	/* Script-mode auto-exit: if the script is exhausted and we've
	   returned to the command loop, exit cleanly. */
	if (impl_->scriptMode && impl_->pendingScript.exhausted()) completeScript();

	/* For socket mode: ensure a client is connected */
	if (out.isSocket() && !impl_->clientConnected)
	{
		if (!out.acceptClient()) return;
		impl_->clientConnected = true;
	}

	while (impl_->state == DbgState::Stopped)
	{
		/* Show PC and current instruction */
		{
			uint32_t pc = m68k_getPC_public();
			uint16_t opcode = DbgWord(pc);
			uint32_t disasmPC = pc;
			auto disasm = Disassemble(disasmPC);
			out.write("$%08X: %04X  %s\n", pc, opcode, disasm.c_str());
		}

		out.write("(dbg) ");
		out.endResponse();
		out.flush();

		if (!out.readLine(buf, sizeof(buf)))
		{
			if (out.isSocket())
			{
				/* Client disconnected — wait for new client */
				out.closeClient();
				impl_->clientConnected = false;
				if (!out.acceptClient()) return;
				impl_->clientConnected = true;
				continue;
			}
			out.write("\n");
			if (scriptUnfinished()) failUnfinishedScript("end of input at the debugger prompt");
			EndRun(kExitOk);
		}

		/* Strip trailing newline */
		size_t len = std::strlen(buf);
		if (len > 0 && buf[len - 1] == '\n') buf[len - 1] = '\0';

		std::string_view line(buf);

		/* Empty line repeats last command */
		if (line.empty())
		{
			line = impl_->lastLine;
			if (line.empty()) continue;
		}
		else
		{
			impl_->lastLine = std::string(line);
		}

		bool unknown = false;
		runLine(line, unknown);
	}
}

/* ── CPU hooks ──────────────────────────────────────── */

/* A step, until, finish or next is done: the script goes on, or the prompt. */
bool Debugger::afterExecution()
{
	if (!resumeAfterExecution()) commandLoop();
	return true;
}

/* ^C: whatever was still to run is dropped and the prompt comes up. */
void Debugger::interrupted()
{
	impl_->heldCommands.clear();
	stop("interrupted");
	commandLoop();
}

bool Debugger::instructionHook(uint32_t pc)
{
	/* SIGINT check */
	if (s_interrupted)
	{
		s_interrupted = 0;
		interrupted();
		return true;
	}

	/* Already stopped → enter command loop */
	if (impl_->state == DbgState::Stopped)
	{
		commandLoop();
		return true;
	}

	/* Stepping mode */
	if (impl_->state == DbgState::Stepping)
	{
		if (--impl_->stepsRemaining == 0)
		{
			stop("step completed");
			return afterExecution();
		}
		/* Show each intermediate instruction */
		{
			uint16_t opcode = DbgWord(pc);
			uint32_t disasmPC = pc;
			auto disasm = Disassemble(disasmPC);
			impl_->io->write("$%08X: %04X  %s\n", pc, opcode, disasm.c_str());
		}
	}

	/* Until check */
	if (impl_->untilAddr != 0 && pc == impl_->untilAddr)
	{
		stop("until reached");
		return afterExecution();
	}

	/* Finish check: SP >= saved SP and RTS/RTD/RTE */
	if (impl_->finishing)
	{
		uint32_t d[8], a[8];
		m68k_getRegs(d, a);
		uint32_t sp = a[7];
		if (sp >= impl_->finishSP)
		{
			uint16_t opcode = DbgWord(pc);
			if (opcode == 0x4E75 || opcode == 0x4E74 || opcode == 0x4E73)
			{
				stop("finish completed");
				return afterExecution();
			}
		}
	}

	/* Next check: SP >= saved SP */
	if (impl_->nexting)
	{
		uint32_t d[8], a[8];
		m68k_getRegs(d, a);
		uint32_t sp = a[7];
		if (sp >= impl_->nextSP)
		{
			impl_->nexting = false;
			/* If there are remaining steps from a 'next N', keep stepping */
			if (impl_->nextRemaining > 1)
			{
				uint16_t opcode = DbgWord(pc);
				uint32_t disasmPC = pc;
				auto disasm = Disassemble(disasmPC);
				impl_->io->write("$%08X: %04X  %s\n", pc, opcode, disasm.c_str());
				impl_->nextRemaining--;
				/* Check if this instruction is also a call */
				bool isCall = false;
				if ((opcode & 0xFF00) == 0x6100) isCall = true;
				if ((opcode & 0xFFC0) == 0x4E80) isCall = true;
				if ((opcode & 0xF000) == 0xA000) isCall = true;
				if (isCall)
				{
					impl_->nexting = true;
					impl_->nextSP = sp;
				}
				else
				{
					setStepping(impl_->nextRemaining);
					impl_->nextRemaining = 0;
				}
				return true;
			}
			stop("next completed");
			return afterExecution();
		}
	}

	/* Instruction-count breakpoint */
	if (impl_->insnBreakCount != 0 && g_instructionCount >= impl_->insnBreakCount)
	{
		uint32_t id = impl_->insnBreakId;
		InstructionCount target = impl_->insnBreakCount;
		bool wasScriptOwned = impl_->insnBreakScriptOwned;
		impl_->insnBreakCount = 0; /* one-shot */
		impl_->insnBreakScriptOwned = false;
		impl_->io->write("Breakpoint %u at instruction #%" PRIu64 "\n", id, target);
		stop("");
		if (wasScriptOwned && tryResumeScript(nullptr)) return true;
		commandLoop();
		return true;
	}

	/* Cycle-count breakpoint */
	if (impl_->cycleBreakCount != 0 && g_ict.getCurrent() >= impl_->cycleBreakCount)
	{
		uint32_t id = impl_->cycleBreakId;
		ScaledCycleCount target = impl_->cycleBreakCount;
		bool wasScriptOwned = impl_->cycleBreakScriptOwned;
		impl_->cycleBreakCount = 0; /* one-shot */
		impl_->cycleBreakScriptOwned = false;
		impl_->io->write("Breakpoint %u at unit %" PRIu64 "\n", id, target);
		stop("");
		if (wasScriptOwned && tryResumeScript(nullptr)) return true;
		commandLoop();
		return true;
	}

	/* Breakpoint check */
	auto *bp = lookupByAddr(pc);
	if (bp)
	{
		/* Evaluate condition if present */
		if (!bp->condition.empty())
		{
			auto ctx = BuildExprContext();
			std::string err;
			if (!ExprCheck(bp->condition, ctx, err))
			{
				return false; /* condition not met */
			}
		}

		/* Ignore count — decrement and skip if still positive */
		auto *mutableBp = const_cast<Breakpoint *>(bp);
		if (mutableBp->ignoreCount > 0)
		{
			--mutableBp->ignoreCount;
			return false;
		}

		impl_->io->write("Breakpoint %u at $%08X\n", bp->id, pc);

		if (fireBreakpoint(*bp)) return true;

		commandLoop();
		return true;
	}

	/* Instruction tracing */
	if (impl_->trInsn)
	{
		uint16_t opcode = DbgWord(pc);
		uint32_t disasmPC = pc;
		auto disasm = Disassemble(disasmPC);
		uint32_t d[8], a[8];
		m68k_getRegs(d, a);
		impl_->io->write("%" PRIu64 " %08X: %04X  %-30s D=%08X %08X %08X %08X %08X %08X %08X %08X "
						 "A=%08X %08X %08X %08X %08X %08X %08X %08X\n",
						 g_instructionCount, pc, opcode, disasm.c_str(), d[0], d[1], d[2], d[3],
						 d[4], d[5], d[6], d[7], a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
	}

	return false;
}

/* The selector of a dispatch trap, where it is passed in a register.
   ParamLoc::Stack is 0, so idx would be -1: a selector on the stack is not read
   (reading dregs[-1] was an out-of-bounds read). */
static bool RegisterSelector(uint16_t trapWord, uint16_t &selector)
{
	const auto *info = g_trapDefs.dispatchInfo(trapWord);
	const int idx = info ? static_cast<int>(info->selectorParam.loc) - 1 : -1;
	if (idx < 0) return false;
	uint32_t dregs[8], aregs[8];
	m68k_getRegs(dregs, aregs);
	selector = static_cast<uint16_t>(idx < 8 ? dregs[idx] : aregs[idx - 8]);
	return true;
}

bool Debugger::trapHook(uint16_t trapWord)
{
	/* Trap breakpoint check */
	auto *bp = lookupByTrap(trapWord);

	/* Check for subtrap breakpoints on dispatch traps */
	uint16_t selector = 0;
	if (!bp && g_trapDefs.isDispatch(trapWord) && RegisterSelector(trapWord, selector))
		bp = lookupBySubtrap(trapWord, selector);

	if (bp)
	{
		/* Evaluate condition if present */
		if (!bp->condition.empty())
		{
			auto ctx = BuildExprContext();
			std::string err;
			if (!ExprCheck(bp->condition, ctx, err))
			{
				return false;
			}
		}

		/* Ignore count — decrement and skip if still positive */
		auto *mutableBp = const_cast<Breakpoint *>(bp);
		if (mutableBp->ignoreCount > 0)
		{
			--mutableBp->ignoreCount;
			return false;
		}

		if (bp->subtrapSelector != 0)
			impl_->io->write("Breakpoint %u on subtrap %s ($%04X sel $%02X)\n", bp->id,
							 SymbolsSubtrapName(bp->trapWord, bp->subtrapSelector), trapWord,
							 bp->subtrapSelector);
		else
			impl_->io->write("Breakpoint %u on trap %s ($%04X)\n", bp->id,
							 SymbolsTrapName(trapWord), trapWord);

		fireBreakpoint(*bp);

		return true; /* instructionHook will enter command loop */
	}

	return false;
}

bool Debugger::memoryHook(uint32_t addr, uint32_t size, char direction, uint32_t oldVal,
						  uint32_t newVal)
{
	for (auto &wp : impl_->watchpoints)
	{
		if (!wp.enabled) continue;

		/* Check direction match */
		if (wp.mode == 'W' && direction != 'W') continue;
		if (wp.mode == 'R' && direction != 'R') continue;
		/* 'A' matches both */

		/* Check range overlap */
		uint32_t wpEnd = wp.address + wp.length;
		uint32_t accEnd = addr + size;
		if (addr >= wpEnd || accEnd <= wp.address) continue;

		/* Check value condition */
		if (wp.hasValCond)
		{
			uint32_t val = (direction == 'W') ? newVal : oldVal;
			bool match = false;
			switch (wp.valCondOp)
			{
				case 0:
					match = (val == wp.valCondValue);
					break;
				case 1:
					match = (val != wp.valCondValue);
					break;
				case 2:
					match = (val < wp.valCondValue);
					break;
				case 3:
					match = (val > wp.valCondValue);
					break;
				case 4:
					match = (val <= wp.valCondValue);
					break;
				case 5:
					match = (val >= wp.valCondValue);
					break;
				case 6:
					match = (val & wp.valCondValue) != 0;
					break;
			}
			if (!match) continue;
		}

		const char *dirStr = (direction == 'W') ? "write" : "read";
		impl_->io->write("Watchpoint %u hit: %s at $%08X (old=$%08X new=$%08X)\n", wp.id, dirStr,
						 addr, oldVal, newVal);
		stop("");
		return true;
	}
	return false;
}
