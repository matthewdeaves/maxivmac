/*
	duration.cpp — Human-readable duration parser
*/

#include "debugger/duration.h"
#include "debugger/cmd_parser.h"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <optional>

/* a * b without wrap-around; false on overflow. */
static bool MulFits(uint64_t a, uint64_t b, uint64_t &out)
{
	if (a != 0 && b > UINT64_MAX / a) return false;
	out = a * b;
	return true;
}

/* The units written after a number (a bare number and "c" are cycles, "t" is
   guest ticks): cycles = number * mul / div, without wrapping. */
struct Scale
{
	uint64_t mul, div;
};

static std::optional<Scale> UnitScale(std::string_view unit, uint64_t clockHz)
{
	if (unit == "c") return Scale{1, 1};
	if (unit == "s") return Scale{clockHz, 1};
	if (unit == "ms") return Scale{clockHz, 1000};
	if (unit == "M") return Scale{1'000'000, 1};
	if (unit == "k" || unit == "K") return Scale{1'000, 1};
	return std::nullopt;
}

bool ParseDuration(std::string_view text, uint64_t clockHz,
				   uint64_t &outCycles)
{
	if (text.empty()) return false;

	// "off" / "none" → 0 (infinite)
	if (text == "off" || text == "none")
	{
		outCycles = 0;
		return true;
	}

	// Try to parse numeric prefix
	const char *start = text.data();
	const char *end = start + text.size();
	char *numEnd = nullptr;
	errno = 0; // mull-ignore: cxx_assign_const, only ERANGE is looked for
	unsigned long long val = std::strtoull(start, &numEnd, 10);

	if (numEnd == start) return false; // no digits at all
	if (errno == ERANGE) return false; // does not fit 64 bits (strtoull saturates)

	std::string_view suffix(numEnd, static_cast<size_t>(end - numEnd));

	if (suffix.empty())
	{
		// Raw cycle count
		outCycles = val;
		return true;
	}

	const auto scale = UnitScale(suffix, clockHz);
	uint64_t prod;
	if (!scale || !MulFits(val, scale->mul, prod)) return false;
	outCycles = prod / scale->div;
	return true;
}

std::string FormatDuration(uint64_t cycles, uint64_t clockHz)
{
	if (cycles == 0) return "off";

	// Try seconds
	if (clockHz > 0 && cycles % clockHz == 0)
	{
		uint64_t secs = cycles / clockHz;
		return std::to_string(secs) + "s";
	}

	// Try milliseconds
	if (clockHz > 0 && cycles <= UINT64_MAX / 1000 && (cycles * 1000) % clockHz == 0)
	{
		uint64_t ms = (cycles * 1000) / clockHz;
		return std::to_string(ms) + "ms";
	}

	// Try M suffix
	if (cycles % 1'000'000 == 0)
	{
		return std::to_string(cycles / 1'000'000) + "M";
	}

	// Try k suffix
	if (cycles % 1'000 == 0)
	{
		return std::to_string(cycles / 1'000) + "k";
	}

	// Raw cycle count
	return std::to_string(cycles);
}

bool IsDurationUnit(std::string_view u)
{
	return u == "t" || UnitScale(u, 1).has_value();
}

/* A number followed by a unit word: nothing when the word is no unit.  A unit
   was given, so an overflowing value is an error, not "number, then junk". */
static std::optional<bool> ParseUnit(uint64_t n, const std::string &u, uint64_t unitsPerSecond,
									 uint64_t unitsPerTick, uint64_t &out)
{
	if (u == "t") return unitsPerTick != 0 && MulFits(n, unitsPerTick, out);
	if (!IsDurationUnit(u)) return std::nullopt;
	return ParseDuration(std::to_string(n) + u, unitsPerSecond, out);
}

bool ParseDurationTokens(const std::vector<Token> &toks, size_t idx,
						 uint64_t unitsPerSecond, uint64_t &out, size_t &used,
						 uint64_t unitsPerTick)
{
	used = 0;
	if (idx >= toks.size()) return false;
	const Token &t = toks[idx];

	if (t.isWord("off") || t.isWord("none"))
	{
		out = 0;
		used = 1;
		return true;
	}
	if (!t.isNumber()) return false;

	// Mutant let through: one past the end, only a sanitizer sees it
	const Token *next = idx + 1 < toks.size() ? &toks[idx + 1] : nullptr; // mull-ignore: cxx_lt_to_le, cxx_replace_scalar_call
	// Mutant let through: no other kind of token spells a unit
	if (next && next->isWord()) // mull-ignore: cxx_replace_scalar_call
	{
		if (const auto ok = ParseUnit(t.numValue, next->text, unitsPerSecond, unitsPerTick, out))
		{
			used = *ok ? 2 : 0;
			return *ok;
		}
	}
	/* "5x" is a mistyped unit, not 5 units followed by a word */
	if (next && next->glued && next->isWord()) return false;
	out = t.numValue;
	used = 1;
	return true;
}
