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

std::vector<Token> Tokenize(std::string_view line)
{
	std::vector<Token> tokens;
	int pos = 0;
	int len = static_cast<int>(line.size());

	while (pos < len)
	{
		/* Skip whitespace */
		const int before = pos;
		while (pos < len && IsBlank(line[pos]))
			++pos;
		if (pos >= len) break;
		const bool glued = pos == before && !tokens.empty();

		char c = line[pos];

		/* "# ..." after a command is a comment (#100 and #-5 are not) */
		if (c == '#' && !glued && !tokens.empty() && (pos + 1 >= len || IsBlank(line[pos + 1])))
			break;
		const size_t made = tokens.size();
		struct MarkGlued /* every branch below adds at most one token */
		{
			std::vector<Token> &toks;
			size_t made;
			bool glued;
			~MarkGlued()
			{
				if (toks.size() > made) toks.back().glued = glued;
			}
		} mark{tokens, made, glued};

		/* Quoted string — everything between quotes is one Word token */
		if (c == '"')
		{
			++pos; /* skip opening quote */
			Token t;
			t.kind = Token::Kind::Word;
			/* \" and \\ stand for the second character; any other
			   backslash is an ordinary one */
			while (pos < len && line[pos] != '"')
			{
				if (line[pos] == '\\' && pos + 1 < len && (line[pos + 1] == '"' || line[pos + 1] == '\\'))
					++pos;
				t.text += line[pos++];
			}
			t.numValue = 0;
			t.quoted = true;
			t.unterminated = pos >= len;
			tokens.push_back(std::move(t));
			if (pos < len) ++pos; /* skip closing quote */
			continue;
		}

		/* Multi-char operators */
		if (pos + 1 < len)
		{
			char c2 = line[pos + 1];
			if ((c == '=' && c2 == '=') || (c == '!' && c2 == '=') || (c == '<' && c2 == '=') ||
				(c == '>' && c2 == '=') || (c == '&' && c2 == '&') || (c == '-' && c2 == '-'))
			{
				Token t;
				t.kind = Token::Kind::Operator;
				t.text = std::string(line.substr(pos, 2));
				t.numValue = 0;
				tokens.push_back(std::move(t));
				pos += 2;
				continue;
			}
		}

		/* Single-char operators */
		if (c == '<' || c == '>' || c == '&' || c == '+' || c == '-' || c == '=' || c == '*' ||
			c == '(' || c == ')' || c == '/' || c == '#')
		{
			Token t;
			t.kind = Token::Kind::Operator;
			t.text = std::string(1, c);
			t.numValue = 0;
			tokens.push_back(std::move(t));
			++pos;
			continue;
		}

		/* $hex literal */
		if (c == '$')
		{
			int start = pos;
			++pos;
			while (pos < len && std::isxdigit(static_cast<unsigned char>(line[pos])))
				++pos;
			auto text = std::string(line.substr(start, pos - start));
			Token t;
			t.kind = Token::Kind::Number;
			t.text = text;
			/* "$", "0x" or an over-long literal is not a number: make it a Word so the
			   command reports an error instead of using a garbage numValue. */
			if (!ParseNumber(text, t.numValue)) t.kind = Token::Kind::Word;
			tokens.push_back(std::move(t));
			continue;
		}

		/* 0x hex or plain decimal */
		if (std::isdigit(static_cast<unsigned char>(c)))
		{
			int start = pos;
			if (c == '0' && pos + 1 < len && (line[pos + 1] == 'x' || line[pos + 1] == 'X'))
			{
				pos += 2;
				while (pos < len && std::isxdigit(static_cast<unsigned char>(line[pos])))
					++pos;
			}
			else
			{
				while (pos < len && std::isdigit(static_cast<unsigned char>(line[pos])))
					++pos;
			}
			auto text = std::string(line.substr(start, pos - start));
			Token t;
			t.kind = Token::Kind::Number;
			t.text = text;
			/* "$", "0x" or an over-long literal is not a number: make it a Word so the
			   command reports an error instead of using a garbage numValue. */
			if (!ParseNumber(text, t.numValue)) t.kind = Token::Kind::Word;
			tokens.push_back(std::move(t));
			continue;
		}

		/* Word */
		if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '.')
		{
			int start = pos;
			while (pos < len && (std::isalnum(static_cast<unsigned char>(line[pos])) ||
								 line[pos] == '_' || line[pos] == '.'))
				++pos;
			Token t;
			t.kind = Token::Kind::Word;
			t.text = std::string(line.substr(start, pos - start));
			t.numValue = 0;
			tokens.push_back(std::move(t));
			continue;
		}

		/* Anything else is kept, so that the command it is given to can
		   refuse it instead of it silently disappearing */
		{
			Token t;
			t.kind = Token::Kind::Operator;
			t.text = std::string(1, c);
			t.numValue = 0;
			tokens.push_back(std::move(t));
			++pos;
		}
	}

	/* Sentinel */
	Token end;
	end.kind = Token::Kind::End;
	end.numValue = 0;
	tokens.push_back(std::move(end));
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

	/* Size letter */
	if (pos < len && (spec[pos] == 'b' || spec[pos] == 'w' || spec[pos] == 'l'))
	{
		f.size = spec[pos++];
	}

	/* Format letter */
	if (pos < len && (spec[pos] == 'x' || spec[pos] == 'd' || spec[pos] == 's' ||
					  spec[pos] == 'i' || spec[pos] == 't'))
	{
		f.format = spec[pos++];
	}

	return f;
}
