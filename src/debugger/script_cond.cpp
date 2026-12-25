/*
	script_cond.cpp — `if` and `on` script commands
*/
#include "debugger/script_error.h"
#include "debugger/script_cond.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_script.h"
#include "debugger/duration.h"
#include "debugger/text_history.h"

#include "core/ict_scheduler.h"

#include <string>

static constexpr const char *kIfUsage =
	"Usage: if text \"pattern\" [recent [window]] then <command> [else <command>]";
static constexpr const char *kOnUsage =
	"Usage: on text \"pattern\" [once] do <command>\n"
	"       on list\n"
	"       on clear";

/* Run a command given as tokens (first token = command name). */
static bool RunTokens(Debugger &dbg, const std::vector<Token> &toks)
{
	if (toks.empty() || toks[0].isEnd()) return true;
	auto *entry =
		DispatchCommand(toks[0].text, dbg.commandTable(), dbg.commandTableSize(), &dbg.io());
	if (!entry)
	{
		ScriptError(dbg, "Error: cannot run script command: %s", toks[0].text.c_str());
		return false;
	}
	std::vector<Token> args(toks.begin() + 1, toks.end());
	entry->handler(dbg, args);
	return true;
}

/* ── if ─────────────────────────────────────────────── */

namespace
{
/* The optional `recent [<time>]` of `if`; false after reporting a bad time */
bool ParseRecentWindow(Debugger &dbg, const std::vector<Token> &args, size_t &idx, uint64_t &window)
{
	if (idx >= args.size() || !args[idx].isWord("recent") || args[idx].quoted) return true;
	++idx;
	if (idx >= args.size() || args[idx].isWord("then") || args[idx].isEnd()) return true;
	size_t used;
	if (!ParsePositiveTime(dbg, args, idx, window, used, "the window after 'recent'")) return false;
	idx += used;
	return true;
}

struct IfParts
{
	std::string pattern;
	uint64_t window = 0;
	std::vector<Token> thenCmd;
	std::vector<Token> elseCmd; // empty: there is no `else`
};

/* The words of an `if`; false after reporting what is wrong with them */
bool ParseIf(Debugger &dbg, const std::vector<Token> &args, IfParts &parts)
{
	if (args.size() < 2 || !args[0].isWord("text") || args[1].isEnd())
	{
		ScriptError(dbg, "%s", kIfUsage);
		return false;
	}
	parts.pattern = args[1].text;
	size_t idx = 2;
	parts.window = 5 * ScriptUnitsPerSecond();
	if (!ParseRecentWindow(dbg, args, idx, parts.window)) return false;
	if (idx >= args.size() || !args[idx].isWord("then") || args[idx].quoted)
	{
		ScriptError(dbg, "%s", kIfUsage);
		return false;
	}
	size_t elsePos = FindKeyword(args, idx + 1, "else");
	size_t thenEnd = elsePos == std::string::npos ? args.size() : elsePos;
	parts.thenCmd = SliceTokens(args, idx + 1, thenEnd);
	if (elsePos != std::string::npos)
		parts.elseCmd = SliceTokens(args, elsePos + 1, args.size());
	if (parts.thenCmd.size() < 2 || (elsePos != std::string::npos && parts.elseCmd.size() < 2))
	{
		ScriptError(dbg, "%s", kIfUsage);
		return false;
	}
	return true;
}

bool CheckHandlerCommand(Debugger &dbg, const std::string &command);

/* The entry of a command a script names; nullptr after saying there is none */
auto *ScriptCommandEntry(Debugger &dbg, const std::string &command)
{
	auto *entry = DispatchCommand(command, dbg.commandTable(), dbg.commandTableSize(), &dbg.io());
	if (!entry) ScriptError(dbg, "Error: cannot run script command: %s", command.c_str());
	return entry;
}

/* The command of a branch of `if` is looked up when the line is read, not on
   the day the branch is taken.  False after saying what is wrong. */
bool CheckBranch(Debugger &dbg, const std::vector<Token> &toks)
{
	if (toks.empty()) return true; // no `else`
	const std::string &command = toks[0].text;
	auto *entry = ScriptCommandEntry(dbg, command);
	if (!entry) return false;
	const std::vector<Token> args(toks.begin() + 1, toks.end());
	if (entry->name == "if")
	{
		IfParts inner;
		return ParseIf(dbg, args, inner) && CheckBranch(dbg, inner.thenCmd) &&
			   CheckBranch(dbg, inner.elseCmd);
	}
	const size_t does = FindKeyword(args, 0, "do");
	if (entry->name == "on" && does != std::string::npos && does + 1 < args.size() &&
		!args[does + 1].isEnd())
		return CheckHandlerCommand(dbg, args[does + 1].text);
	return true;
}
} // namespace

void CmdIf(Debugger &dbg, const std::vector<Token> &args)
{
	IfParts parts;
	if (!ParseIf(dbg, args, parts)) return;
	if (!CheckBranch(dbg, parts.thenCmd) || !CheckBranch(dbg, parts.elseCmd)) return;

	ScaledCycleCount now = g_ict.getCurrent();
	uint64_t since = parts.window > now ? 0 : now - parts.window;
	const TextRecord *rec = ScriptTextHistory().find(parts.pattern, since);
	dbg.io().write("if text \"%s\": %s\n", parts.pattern.c_str(), rec ? "yes" : "no");
	RunTokens(dbg, rec ? parts.thenCmd : parts.elseCmd);
}

/* ── on ─────────────────────────────────────────────── */

namespace
{
struct Handler
{
	uint32_t id = 0;
	std::string pattern;
	bool once = false;
	std::vector<Token> command;
	std::string origin; // where `on` was written
};
std::vector<Handler> s_handlers;
uint32_t s_nextHandlerId = 1;
bool s_inHandler = false;

void ListHandlers(Debugger &dbg, const std::vector<Token> &args)
{
	if (!NoMoreArgs(dbg, args, 1)) return;
	if (s_handlers.empty()) dbg.io().write("No text handlers\n");
	for (const auto &h : s_handlers)
		dbg.io().write("  %u: on text \"%s\"%s do %s   (%s)\n", h.id, h.pattern.c_str(),
					   h.once ? " once" : "", h.command[0].text.c_str(), h.origin.c_str());
}

void ClearHandlers(Debugger &dbg, const std::vector<Token> &args)
{
	if (!NoMoreArgs(dbg, args, 1)) return;
	s_handlers.clear();
	dbg.io().write("Cleared the text handlers\n");
}

/* Refuses, and says why, a command that a handler cannot run */
bool CheckHandlerCommand(Debugger &dbg, const std::string &command)
{
	auto *entry = ScriptCommandEntry(dbg, command);
	if (!entry) return false;
	if (!ReactiveCommandAllowed(entry->name))
	{
		ScriptError(dbg,
					"Error: '%.*s' cannot run from a handler (it would resume the guest); "
					"use key, type, click, drag, move, mousedown, mouseup, screenshot, log, "
					"fail, exit, ...",
					static_cast<int>(entry->name.size()), entry->name.data());
		return false;
	}
	return true;
}
} // namespace

// Over STYLE.md's function length limit: parsing of one command's syntax, in
// the order its words are written.
void CmdOn(Debugger &dbg, const std::vector<Token> &args)
{
	if (!args.empty() && args[0].isWord("list")) return ListHandlers(dbg, args);
	if (!args.empty() && args[0].isWord("clear")) return ClearHandlers(dbg, args);
	if (args.size() < 2 || !args[0].isWord("text") || args[1].isEnd())
	{
		ScriptError(dbg, "%s", kOnUsage);
		return;
	}
	size_t idx = 2;
	Handler h;
	h.pattern = args[1].text;
	if (idx < args.size() && args[idx].isWord("once") && !args[idx].quoted)
	{
		h.once = true;
		++idx;
	}
	if (idx >= args.size() || !args[idx].isWord("do") || args[idx].quoted)
	{
		ScriptError(dbg, "%s", kOnUsage);
		return;
	}
	h.command = SliceTokens(args, idx + 1, args.size());
	if (h.command.size() < 2)
	{
		ScriptError(dbg, "%s", kOnUsage);
		return;
	}
	if (!CheckHandlerCommand(dbg, h.command[0].text)) return;
	h.id = s_nextHandlerId++;
	if (const ScriptLine *l = dbg.currentScriptLine())
		h.origin = l->file.empty() ? "typed" : l->file + ":" + std::to_string(l->line);
	else
		h.origin = "typed";
	dbg.io().write("Handler %u: on text \"%s\"%s do %s\n", h.id, h.pattern.c_str(),
				   h.once ? " once" : "", h.command[0].text.c_str());
	s_handlers.push_back(std::move(h));
}

void ScriptRunTextHandlers(std::string_view utf8Text)
{
	if (s_handlers.empty() || s_inHandler) return;
	auto *dbg = Debugger::instance();
	if (!dbg) return;
	s_inHandler = true;
	// Index loop on a copy of the matches: a handler may clear the list.
	std::vector<Handler> fire;
	for (size_t i = 0; i < s_handlers.size();)
	{
		if (utf8Text.find(s_handlers[i].pattern) == std::string_view::npos)
		{
			++i;
			continue;
		}
		fire.push_back(s_handlers[i]);
		if (s_handlers[i].once)
			s_handlers.erase(s_handlers.begin() + static_cast<std::ptrdiff_t>(i));
		else
			++i;
	}
	for (const auto &h : fire)
	{
		dbg->io().write("Handler %u fired: text \"%s\" drawn as \"%.*s\"\n", h.id,
						h.pattern.c_str(), static_cast<int>(utf8Text.size()), utf8Text.data());
		ScriptSetOriginOverride("on text \"" + h.pattern + "\" (" + h.origin + ")");
		RunTokens(*dbg, h.command);
		ScriptSetOriginOverride(std::string());
	}
	s_inHandler = false;
}
