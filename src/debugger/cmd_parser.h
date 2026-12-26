/*
	cmd_parser.h — Tokenizer and command dispatch for debugger
*/
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct Token
{
	enum class Kind
	{
		Word,
		Number,
		Operator,
		End
	};
	Kind kind = Kind::End;
	std::string text;
	uint64_t numValue = 0; // valid when kind == Number
	bool quoted = false; // written "in quotes" (kind is Word)
	bool glued = false;	 // no blank between this token and the one before
	bool unterminated = false; // a quote that was never closed

	bool isWord() const { return kind == Kind::Word; }
	bool isWord(std::string_view s) const { return kind == Kind::Word && text == s; }
	bool isNumber() const { return kind == Kind::Number; }
	bool isOperator() const { return kind == Kind::Operator; }
	bool isOperator(std::string_view s) const { return kind == Kind::Operator && text == s; }
	bool isEnd() const { return kind == Kind::End; }

	// A number that fits 32 bits, as addresses, ids, counts and values do.
	// One that does not is never cut down to some other number.
	bool asU32(uint32_t &out) const
	{
		if (!isNumber() || numValue > UINT32_MAX) return false;
		out = static_cast<uint32_t>(numValue);
		return true;
	}
};

// Tokenize a command line into tokens.
// Returns vector of tokens for parsing by command handlers.
std::vector<Token> Tokenize(std::string_view line);

// Try to parse a token as a hex/decimal number.  Returns true on success.
// Supports $hex, 0xhex, and decimal formats.
bool ParseNumber(std::string_view text, uint64_t &outVal);

// The same for 32-bit callers: a larger number is refused.
inline bool ParseNumber(std::string_view text, uint32_t &outVal)
{
	uint64_t v;
	if (!ParseNumber(text, v) || v > UINT32_MAX) return false;
	outVal = static_cast<uint32_t>(v);
	return true;
}

// Join a leading hyphenated name ("default-timeout") that the tokenizer split
// into Word, Operator(-), Word...  Starts at args[0]; returns the joined name
// and sets `count` to the number of tokens it spans (0 if args[0] is not a word).
std::string JoinHyphenatedName(const std::vector<Token> &args, size_t &count);

// The text of tokens [from, to) as it was written: a blank only where there
// was one, so that "(a0 + 22).w" keeps its size suffix.
std::string JoinTokens(const std::vector<Token> &args, size_t from, size_t to = SIZE_MAX);

class Debugger; // forward

struct CmdEntry
{
	std::string_view name;
	std::string_view shortcut; // empty if none
	void (*handler)(Debugger &dbg, const std::vector<Token> &args);
	std::string_view helpBrief;
	std::string_view helpFull;
	std::string_view category; // "Execution", "Breakpoints", etc.
	bool inHandler = false;	   // an `on` handler may run it: it queues input or
							   // prints, and does not resume the CPU or wait
};

/* The commands an `on` handler may run, as "key, type, ..." */
std::string HandlerCommandNames(const CmdEntry *table, int tableSize);

class DbgIO; // forward

// Find the CmdEntry matching the first token (prefix match).
// Returns nullptr if no match or ambiguous (error printed via io).
// Performs prefix matching on command names and shortcuts.
const CmdEntry *DispatchCommand(std::string_view input, const CmdEntry *table, int tableSize,
								DbgIO *io = nullptr);

/* ── Format spec for the x (examine) command ───────── */

struct FmtSpec
{
	int count = 1;
	char size = 'w';   /* b, w, l */
	char format = 'x'; /* x, d, s, i, t */
	bool rest = false; // something that is none of the above, or a second of one
};

// Parse format specification for the x (examine) command.
// Format: [count][size][format] where size is b/w/l and format is x/d/s/i/t.
FmtSpec ParseFmtSpec(const std::string &spec);
