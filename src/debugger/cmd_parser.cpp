/*
	cmd_parser.cpp — Tokenizer and command dispatch implementation
*/

#include "debugger/cmd_parser.h"
#include "debugger/dbg_io.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

/* Parse a non-empty run of hex digits; false on a bad digit or more than 64 bits. */
static bool ParseHexDigits(std::string_view hex, uint64_t &outVal)
{
	if (hex.empty()) return false;
	uint64_t val = 0;
	for (char c : hex)
	{
		uint64_t d;
		if (c >= '0' && c <= '9')
			d = c - '0';
		else if (c >= 'a' && c <= 'f')
			d = 10 + (c - 'a');
		else if (c >= 'A' && c <= 'F')
			d = 10 + (c - 'A');
		else
			return false;
		if (val >> 60) return false; /* would overflow 64 bits */
		val = (val << 4) | d;
	}
	outVal = val;
	return true;
}

bool ParseNumber(std::string_view text, uint64_t &outVal)
{
	if (text.empty()) return false;

	/* $hex */
	if (text[0] == '$') return ParseHexDigits(text.substr(1), outVal);

	/* 0xhex */
	if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
		return ParseHexDigits(text.substr(2), outVal);

	/* decimal */
	uint64_t val = 0;
	for (char c : text)
	{
		if (c < '0' || c > '9') return false;
		const uint64_t d = static_cast<uint64_t>(c - '0');
		if (val > (UINT64_MAX - d) / 10) return false; /* overflow */
		val = val * 10 + d;
	}
	outVal = val;
	return true;
}

std::string JoinHyphenatedName(const std::vector<Token> &args, size_t &count)
{
	count = 0;
	if (args.empty() || !args[0].isWord()) return {};
	std::string name = args[0].text;
	count = 1;
	while (count + 1 < args.size() && args[count].isOperator("-") && args[count + 1].isWord())
	{
		name += '-';
		name += args[count + 1].text;
		count += 2;
	}
	return name;
}

std::string JoinTokens(const std::vector<Token> &args, size_t from, size_t to)
{
	std::string out;
	for (size_t i = from; i < to && i < args.size() && !args[i].isEnd(); ++i)
	{
		if (i > from && !args[i].glued) out += ' ';
		out += args[i].text;
	}
	return out;
}

static bool IsBlank(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool IsWordChar(char c)
{
	return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.';
}

static Token MakeToken(Token::Kind kind, std::string text)
{
	Token t;
	t.kind = kind;
	t.text = std::move(text);
	t.numValue = 0;
	return t;
}

/* Everything between quotes is one Word token.  \" and \\ stand for the second
   character; any other backslash is an ordinary one. */
static Token ReadQuoted(std::string_view line, size_t &pos)
{
	Token t = MakeToken(Token::Kind::Word, {});
	++pos; /* the opening quote */
	while (pos < line.size() && line[pos] != '"')
	{
		if (line[pos] == '\\' && pos + 1 < line.size() &&
			(line[pos + 1] == '"' || line[pos + 1] == '\\'))
			++pos;
		t.text += line[pos++];
	}
	t.quoted = true;
	t.unterminated = pos >= line.size();
	if (!t.unterminated) ++pos; /* the closing quote */
	return t;
}

/* $hex, 0xhex or plain decimal */
static Token ReadNumber(std::string_view line, size_t &pos)
{
	const size_t start = pos;
	bool hex = line[pos] == '$';
	if (hex)
		++pos;
	else if (line[pos] == '0' && pos + 1 < line.size() &&
			 (line[pos + 1] == 'x' || line[pos + 1] == 'X'))
	{
		hex = true;
		pos += 2;
	}
	const auto isDigit = hex ? [](unsigned char c) { return std::isxdigit(c) != 0; }
							 : [](unsigned char c) { return std::isdigit(c) != 0; };
	while (pos < line.size() && isDigit(static_cast<unsigned char>(line[pos])))
		++pos;
	Token t = MakeToken(Token::Kind::Number, std::string(line.substr(start, pos - start)));
	/* "$", "0x" or an over-long literal is not a number: make it a Word so the
	   command reports an error instead of using a garbage numValue. */
	if (!ParseNumber(t.text, t.numValue)) t.kind = Token::Kind::Word;
	return t;
}

static Token ReadWord(std::string_view line, size_t &pos)
{
	const size_t start = pos;
	while (pos < line.size() && IsWordChar(line[pos]))
		++pos;
	return MakeToken(Token::Kind::Word, std::string(line.substr(start, pos - start)));
}

/* The two-character operators, else one character.  A character that means
   nothing is kept too, so that the command it is given to can refuse it instead
   of it silently disappearing. */
static Token ReadOperator(std::string_view line, size_t &pos)
{
	static constexpr std::string_view kPairs[] = {"==", "!=", "<=", ">=", "&&", "--"};
	const bool pair = std::find(std::begin(kPairs), std::end(kPairs), line.substr(pos, 2)) !=
					  std::end(kPairs);
	Token t = MakeToken(Token::Kind::Operator, std::string(line.substr(pos, pair ? 2 : 1)));
	pos += t.text.size();
	return t;
}

static Token ReadToken(std::string_view line, size_t &pos)
{
	const auto c = static_cast<unsigned char>(line[pos]);
	if (c == '"') return ReadQuoted(line, pos);
	if (c == '$' || std::isdigit(c)) return ReadNumber(line, pos);
	if (IsWordChar(line[pos])) return ReadWord(line, pos);
	return ReadOperator(line, pos);
}

std::vector<Token> Tokenize(std::string_view line)
{
	std::vector<Token> tokens;
	size_t pos = 0;

	while (pos < line.size())
	{
		const size_t before = pos;
		while (pos < line.size() && IsBlank(line[pos]))
			++pos;
		if (pos >= line.size()) break;
		const bool glued = pos == before && !tokens.empty();

		/* "# ..." after a command is a comment (#100 and #-5 are not) */
		if (line[pos] == '#' && !glued && !tokens.empty() &&
			(pos + 1 >= line.size() || IsBlank(line[pos + 1])))
			break;

		tokens.push_back(ReadToken(line, pos));
		tokens.back().glued = glued;
	}

	/* Sentinel */
	tokens.push_back(MakeToken(Token::Kind::End, {}));
	return tokens;
}

const CmdEntry *DispatchCommand(std::string_view input, const CmdEntry *table, int tableSize,
								DbgIO *io)
{
	if (input.empty()) return nullptr;

	std::vector<const CmdEntry *> matches;

	for (int i = 0; i < tableSize; ++i)
	{
		const auto &e = table[i];
		/* Exact match on name or shortcut */
		if (e.name == input || (!e.shortcut.empty() && e.shortcut == input))
		{
			return &e;
		}
		/* Prefix match on name */
		if (e.name.size() > input.size() && e.name.substr(0, input.size()) == input)
		{
			matches.push_back(&e);
		}
	}

	if (matches.size() == 1)
	{
		return matches[0];
	}
	if (matches.size() > 1)
	{
		if (io)
		{
			io->write("Ambiguous command '%.*s'. Candidates:", static_cast<int>(input.size()),
					  input.data());
			for (auto *m : matches)
				io->write(" %.*s", static_cast<int>(m->name.size()), m->name.data());
			io->write("\n");
		}
		else
		{
			std::printf("Ambiguous command '%.*s'. Candidates:", static_cast<int>(input.size()),
						input.data());
			for (auto *m : matches)
				std::printf(" %.*s", static_cast<int>(m->name.size()), m->name.data());
			std::printf("\n");
		}
		return nullptr;
	}

	if (io)
		io->write("Unknown command '%.*s'. Type 'help' for a list.\n",
				  static_cast<int>(input.size()), input.data());
	else
		std::printf("Unknown command '%.*s'. Type 'help' for a list.\n",
					static_cast<int>(input.size()), input.data());
	return nullptr;
}

/* ── Format spec parser for x command ──────────────── */

/* From `pos`, a size letter and a format letter, each at most once, in either
   order as in gdb: x/4xw is x/4wx.  Anything left over is noted in f.rest. */
static void ReadSizeAndFormat(const std::string &spec, size_t pos, FmtSpec &f)
{
	bool sized = false, formatted = false;
	for (; pos < spec.size(); ++pos)
	{
		const char c = spec[pos];
		if (!sized && std::string_view("bwl").find(c) != std::string_view::npos)
		{
			f.size = c;
			sized = true;
		}
		else if (!formatted && std::string_view("xdsit").find(c) != std::string_view::npos)
		{
			f.format = c;
			formatted = true;
		}
		else
			break;
	}
	f.rest = pos < spec.size();
}

FmtSpec ParseFmtSpec(const std::string &spec)
{
	FmtSpec f;
	int pos = 0;
	int len = static_cast<int>(spec.size());

	/* Leading digits = count */
	if (pos < len && spec[pos] >= '0' && spec[pos] <= '9')
	{
		f.count = 0;
		while (pos < len && spec[pos] >= '0' && spec[pos] <= '9')
		{
			f.count = std::min(f.count * 10 + (spec[pos] - '0'), 1 << 20); /* no signed overflow */
			++pos;
		}
	}

	ReadSizeAndFormat(spec, pos, f);
	return f;
}

std::string HandlerCommandNames(const CmdEntry *table, int tableSize)
{
	std::string out;
	for (int i = 0; i < tableSize; ++i)
		if (table[i].inHandler) out += (out.empty() ? "" : ", ") + std::string(table[i].name);
	return out;
}
