/*
	cmd_memory.cpp — Memory examination, modification, and search commands
*/

#include "debugger/script_error.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "debugger/symbols.h"
#include "debugger/expr.h"
#include "debugger/settings.h"
#include "debugger/duration.h"
#include "debugger/cmd_script.h"

#include "core/machine.h"
#include "cpu/m68k.h"
#include "cpu/disasm.h"
#include "lang/type_registry.h"

#include <cstdio>
#include <cstring>

/* ── Build ExprContext from live CPU ────────────────── */

static ExprContext MakeLiveContext()
{
	ExprContext ctx{};
	m68k_getRegs(ctx.dregs, ctx.aregs);
	ctx.pc = m68k_getPC_public();
	ctx.sr = m68k_getSR_public();
	ctx.readLong = [](uint32_t addr) -> uint32_t { return get_vm_long(addr); };
	ctx.readWord = [](uint32_t addr) -> uint16_t { return get_vm_word(addr); };
	ctx.readByte = [](uint32_t addr) -> uint8_t { return get_vm_byte(addr); };
	return ctx;
}

/* ── Parse address from token ──────────────────────── */
[[maybe_unused]]
static bool ParseAddr(const Token &tok, uint32_t &addr)
{
	if (tok.isNumber())
	{
		addr = tok.numValue;
		return true;
	}
	if (tok.isWord())
	{
		uint16_t tw;
		if (SymbolsResolve(tok.text, addr, tw)) return true;

		/* Try as expression (register name) */
		auto ctx = MakeLiveContext();
		std::string err;
		if (ExprEval(tok.text, ctx, addr, err)) return true;
	}
	return false;
}

/* ParseFmtSpec lives in cmd_parser.cpp (declared in cmd_parser.h) */

void CmdExamine(Debugger &dbg, const std::vector<Token> &args)
{

	FmtSpec fmt;
	int argIdx = 0;

	/* Check for /FMT — may be split across multiple tokens (e.g. / 4 b) */
	if (!args.empty() && args[0].isOperator("/"))
	{
		++argIdx;
		/* Reassemble format spec from tokens until we hit something
		   that looks like an address */
		auto isFmtChar = [](char c)
		{
			return c == 'b' || c == 'w' || c == 'l' || c == 'x' || c == 'd' || c == 's' ||
				   c == 'i' || c == 't';
		};
		auto allFmtChars = [&](const std::string &s)
		{
			for (char c : s)
				if (!isFmtChar(c)) return false;
			return !s.empty();
		};
		std::string fmtStr;
		while (argIdx < static_cast<int>(args.size()))
		{
			auto &tok = args[argIdx];
			if (tok.isEnd()) break;
			/* Leading count (digits) — only valid at the start */
			if (tok.isNumber() && fmtStr.empty())
			{
				fmtStr += tok.text;
				++argIdx;
				continue;
			}
			/* Word token whose characters are all valid format letters
			   (e.g. "wx", "b", "ld") — accept whether count preceded or not */
			if (tok.isWord() && allFmtChars(tok.text))
			{
				fmtStr += tok.text;
				++argIdx;
				continue;
			}
			break;
		}
		if (!fmtStr.empty()) fmt = ParseFmtSpec(fmtStr);
	}

	if (argIdx >= static_cast<int>(args.size()) || args[argIdx].isEnd())
	{
		ScriptError(dbg, "Usage: x[/FMT] <addr>");
		return;
	}

	/* Parse address — may be an expression.
	   For /t format, only take one token as the address so the rest
	   can be parsed as type name and optional variant. */
	uint32_t addr;
	if (fmt.format == 't')
	{
		/* Single token address for /t */
		auto ctx = MakeLiveContext();
		std::string err;
		if (!ExprEval(args[argIdx].text, ctx, addr, err))
		{
			ScriptError(dbg, "Cannot evaluate address: %s", err.c_str());
			return;
		}
		++argIdx;
	}
	else
	{
		/* Build expression string from remaining tokens */
		std::string exprStr;
		for (int i = argIdx; i < static_cast<int>(args.size()); ++i)
		{
			if (args[i].isEnd()) break;
			if (!exprStr.empty()) exprStr += ' ';
			exprStr += args[i].text;
		}
		auto ctx = MakeLiveContext();
		std::string err;
		if (!ExprEval(exprStr, ctx, addr, err))
		{
			ScriptError(dbg, "Cannot evaluate address: %s", err.c_str());
			return;
		}
	}

	/* Disassembly mode */
	if (fmt.format == 'i')
	{
		uint32_t pc = addr;
		for (int i = 0; i < fmt.count; ++i)
		{
			uint32_t thisPC = pc;
			auto text = Disassemble(pc);
			dbg.io().write("$%08X: %s\n", thisPC, text.c_str());
		}
		return;
	}

	/* String mode */
	if (fmt.format == 's')
	{
		dbg.io().write("$%08X: \"", addr);
		for (int i = 0; i < 256; ++i)
		{
			uint8_t c = get_vm_byte(addr + i);
			if (c == 0) break;
			if (c >= 0x20 && c < 0x7F)
				dbg.io().write("%c", c);
			else
				dbg.io().write("\\x%02X", c);
		}
		dbg.io().write("\"\n");
		return;
	}

	/* Type-aware structured dump */
	if (fmt.format == 't')
	{
		std::string typeName;
		std::string variant;

		for (int i = argIdx; i < static_cast<int>(args.size()); ++i)
		{
			if (args[i].isEnd()) break;
			if (args[i].isWord())
			{
				if (typeName.empty())
					typeName = args[i].text;
				else if (variant.empty())
					variant = args[i].text;
			}
		}

		if (typeName.empty())
		{
			ScriptError(dbg, "Usage: x/t <addr> <TypeName> [variant]");
			return;
		}

		auto &tr = g_typeRegistry();
		if (!tr.has(typeName))
		{
			ScriptError(dbg, "Unknown type: %s", typeName.c_str());
			return;
		}

		dbg.io().write("%s", tr.format(typeName, addr, variant).c_str());
		return;
	}

	/* Hex/decimal dump */
	int bytesPerUnit = (fmt.size == 'b') ? 1 : (fmt.size == 'l') ? 4 : 2;
	int perRow = (fmt.size == 'b') ? 16 : (fmt.size == 'l') ? 4 : 8;

	for (int i = 0; i < fmt.count; ++i)
	{
		if (i % perRow == 0)
		{
			if (i > 0) dbg.io().write("\n");
			dbg.io().write("$%08X:", addr + i * bytesPerUnit);
		}

		uint32_t val;
		uint32_t a = addr + i * bytesPerUnit;
		if (bytesPerUnit == 1)
			val = get_vm_byte(a);
		else if (bytesPerUnit == 2)
			val = get_vm_word(a);
		else
			val = get_vm_long(a);

		if (fmt.format == 'd')
		{
			dbg.io().write(" %u", val);
		}
		else
		{
			if (bytesPerUnit == 1)
				dbg.io().write(" %02X", val);
			else if (bytesPerUnit == 2)
				dbg.io().write(" %04X", val);
			else
				dbg.io().write(" %08X", val);
		}
	}
	dbg.io().write("\n");
}

void CmdPrint(Debugger &dbg, const std::vector<Token> &args)
{

	if (args.empty() || args[0].isEnd())
	{
		ScriptError(dbg, "Usage: print <expr>");
		return;
	}

	/* Build expression string from all tokens */
	std::string exprStr;
	for (auto &tok : args)
	{
		if (tok.isEnd()) break;
		if (!exprStr.empty()) exprStr += ' ';
		exprStr += tok.text;
	}

	auto ctx = MakeLiveContext();
	uint32_t val;
	std::string err;
	if (ExprEval(exprStr, ctx, val, err))
	{
		dbg.io().write("$%08X (%u)\n", val, val);
	}
	else
	{
		ScriptError(dbg, "Error: %s", err.c_str());
	}
}

void CmdSet(Debugger &dbg, const std::vector<Token> &args)
{

	if (args.empty() || args[0].isEnd())
	{
		ScriptError(dbg, "Usage: set <target> = <value>\n"
						 "       set <setting> <value>");
		return;
	}

	/* Check if this is a settings command: no '=' sign and first token
	   matches a known setting name. */
	bool hasEquals = false;
	for (auto &tok : args)
	{
		if (tok.isOperator("=")) { hasEquals = true; break; }
		if (tok.isEnd()) break;
	}

	if (!hasEquals && args[0].isWord() && !args[0].isOperator("*"))
	{
		/* Setting names contain hyphens, which the tokenizer splits. */
		size_t nameToks = 0;
		const std::string name = JoinHyphenatedName(args, nameToks);
		auto &defs = SettingsList();
		for (auto &d : defs)
		{
			if (d.name != name) continue;
			/* Found a matching setting */
			if (args.size() <= nameToks || args[nameToks].isEnd())
			{
				std::string val;
				SettingFormat(name, val);
				dbg.io().write("%.*s = %s\n",
							   static_cast<int>(d.name.size()), d.name.data(),
							   val.c_str());
				return;
			}
			switch (d.type)
			{
			case SettingType::Bool:
			{
				bool v;
				const Token &a1 = args[nameToks];
				if (a1.isWord("on") || a1.isWord("true") || a1.isWord("yes") ||
					(a1.isNumber() && a1.numValue != 0))
					v = true;
				else if (a1.isWord("off") || a1.isWord("false") || a1.isWord("no") ||
						 (a1.isNumber() && a1.numValue == 0))
					v = false;
				else
				{
					ScriptError(dbg, "Expected on/off for '%.*s'",
								   static_cast<int>(d.name.size()), d.name.data());
					return;
				}
				SettingSetBool(name, v);
				dbg.io().write("%.*s = %s\n",
							   static_cast<int>(d.name.size()), d.name.data(),
							   v ? "on" : "off");
				return;
			}
			case SettingType::UInt64:
			{
				// Durations: 5s, 500ms, 5M, 100k, off, or a raw number
				// (scheduler units; see ScriptUnitsPerSecond()).
				uint64_t units;
				size_t used;
				if (!ParseDurationTokens(args, nameToks, ScriptUnitsPerSecond(), units, used))
				{
					ScriptError(dbg, "Expected number or duration for '%.*s'",
								   static_cast<int>(d.name.size()), d.name.data());
					return;
				}
				SettingSetUInt64(name, units);
				std::string val;
				SettingFormat(name, val);
				dbg.io().write("%.*s = %s\n",
							   static_cast<int>(d.name.size()), d.name.data(),
							   val.c_str());
				return;
			}
			case SettingType::String:
			{
				// SettingSetString not implemented yet
				ScriptError(dbg, "String settings not yet supported");
				return;
			}
			}
		}
	}

	if (args.size() < 3)
	{
		ScriptError(dbg, "Usage: set <target> = <value>");
		return;
	}

	/* Find '=' token */
	int eqIdx = -1;
	for (int i = 0; i < static_cast<int>(args.size()); ++i)
	{
		if (args[i].isOperator("="))
		{
			eqIdx = i;
			break;
		}
	}
	if (eqIdx < 1)
	{
		ScriptError(dbg, "Expected '=' in set command");
		return;
	}

	/* Parse value expression */
	std::string valStr;
	for (int i = eqIdx + 1; i < static_cast<int>(args.size()); ++i)
	{
		if (args[i].isEnd()) break;
		if (!valStr.empty()) valStr += ' ';
		valStr += args[i].text;
	}
	auto ctx = MakeLiveContext();
	uint32_t val;
	std::string err;
	if (!ExprEval(valStr, ctx, val, err))
	{
		ScriptError(dbg, "Cannot evaluate value: %s", err.c_str());
		return;
	}

	/* Target is memory: *addr or *addr.w or *addr.l */
	if (args[0].isOperator("*"))
	{
		/* Parse address from tokens between * and = */
		std::string addrStr;
		int sizeBytes = 1; /* default byte */
		for (int i = 1; i < eqIdx; ++i)
		{
			if (args[i].isEnd()) break;
			/* Check for .w .l suffix */
			if (args[i].text == ".w")
			{
				sizeBytes = 2;
				continue;
			}
			if (args[i].text == ".l")
			{
				sizeBytes = 4;
				continue;
			}
			if (!addrStr.empty()) addrStr += ' ';
			addrStr += args[i].text;
		}

		uint32_t addr;
		if (!ExprEval(addrStr, ctx, addr, err))
		{
			ScriptError(dbg, "Cannot evaluate address: %s", err.c_str());
			return;
		}

		if (sizeBytes == 1)
			put_vm_byte(addr, static_cast<uint8_t>(val));
		else if (sizeBytes == 2)
			put_vm_word(addr, static_cast<uint16_t>(val));
		else
			put_vm_long(addr, val);

		dbg.io().write("$%08X <- $%0*X\n", addr, sizeBytes * 2, val);
		return;
	}

	/* Target is a register */
	if (args[0].isWord())
	{
		auto &name = args[0].text;
		/* Register writes need direct access to the CPU state.
		   For now, we support writing via ExprContext mapping. */
		// The plan says to use m68k_dreg(n) = val etc. but those are
		// macros inside m68k.cpp. We'd need a setter API.
		// For now, print that register writes are not yet supported.
		ScriptError(dbg, "Register write '%s' = $%08X — not yet supported", name.c_str(), val);
		return;
	}

	ScriptError(dbg, "Cannot parse target");
}

void CmdFind(Debugger &dbg, const std::vector<Token> &args)
{

	if (args.size() < 3)
	{
		ScriptError(dbg, "Usage: find <start> <end> <pattern>");
		return;
	}

	uint32_t start = 0, end = 0;
	if (args[0].isNumber())
		start = args[0].numValue;
	else
	{
		ScriptError(dbg, "Expected start address");
		return;
	}
	if (args[1].isNumber())
		end = args[1].numValue;
	else
	{
		ScriptError(dbg, "Expected end address");
		return;
	}

	/* Build pattern from remaining tokens */
	std::vector<int> pattern; /* -1 = wildcard, 0-255 = byte */

	for (int i = 2; i < static_cast<int>(args.size()); ++i)
	{
		if (args[i].isEnd()) break;
		auto &text = args[i].text;

		/* Check for quoted string */
		if (text.size() >= 2 && text[0] == '"' && text.back() == '"')
		{
			for (size_t j = 1; j + 1 < text.size(); ++j)
				pattern.push_back(static_cast<uint8_t>(text[j]));
			continue;
		}

		/* ?? wildcard */
		if (text == "??")
		{
			pattern.push_back(-1);
			continue;
		}

		/* Hex byte pair */
		uint32_t val;
		if (ParseNumber(text, val))
		{
			if (val <= 0xFF)
			{
				pattern.push_back(static_cast<int>(val));
			}
			else
			{
				/* Multi-byte number: push bytes big-endian */
				if (val > 0xFFFF)
				{
					pattern.push_back(static_cast<int>((val >> 24) & 0xFF));
					pattern.push_back(static_cast<int>((val >> 16) & 0xFF));
				}
				if (val > 0xFF)
				{
					pattern.push_back(static_cast<int>((val >> 8) & 0xFF));
				}
				pattern.push_back(static_cast<int>(val & 0xFF));
			}
			continue;
		}

		ScriptError(dbg, "Cannot parse pattern element '%s'", text.c_str());
		return;
	}

	if (pattern.empty())
	{
		ScriptError(dbg, "No pattern specified");
		return;
	}

	int found = 0;
	int maxFound = 64;
	uint32_t patLen = static_cast<uint32_t>(pattern.size());

	for (uint32_t addr = start; addr + patLen <= end && found < maxFound; ++addr)
	{
		bool match = true;
		for (uint32_t j = 0; j < patLen; ++j)
		{
			if (pattern[j] == -1) continue; /* wildcard */
			if (get_vm_byte(addr + j) != static_cast<uint8_t>(pattern[j]))
			{
				match = false;
				break;
			}
		}
		if (match)
		{
			dbg.io().write("$%08X:", addr);
			for (uint32_t j = 0; j < patLen && j < 16; ++j)
				dbg.io().write(" %02X", get_vm_byte(addr + j));
			dbg.io().write("\n");
			++found;
		}
	}

	if (found == 0)
		dbg.io().write("Pattern not found\n");
	else
		dbg.io().write("%d match%s\n", found, found == 1 ? "" : "es");
}

void CmdDisas(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		ScriptError(dbg, "Usage: disas <start> [<end> | +<len>]");
		return;
	}

	auto ctx = MakeLiveContext();
	std::string err;

	uint32_t start;
	if (!ExprEval(args[0].text, ctx, start, err))
	{
		ScriptError(dbg, "Error: %s", err.c_str());
		return;
	}

	uint32_t end = start + 64; /* default: 64 bytes */
	if (args.size() >= 2 && !args[1].isEnd())
	{
		if (!args[1].text.empty() && args[1].text[0] == '+')
		{
			/* disas $start +len */
			uint32_t len;
			auto lenText = std::string_view(args[1].text).substr(1);
			if (!ParseNumber(lenText, len))
			{
				ScriptError(dbg, "Error: invalid length");
				return;
			}
			end = start + len;
		}
		else
		{
			/* disas $start $end */
			if (!ExprEval(args[1].text, ctx, end, err))
			{
				ScriptError(dbg, "Error: %s", err.c_str());
				return;
			}
		}
	}

	/* Disassemble from start until we reach or pass end */
	uint32_t pc = start;
	while (pc < end)
	{
		uint32_t thisPC = pc;
		auto text = Disassemble(pc); /* pc advanced past insn */
		dbg.io().write("$%08X: %s\n", thisPC, text.c_str());
		if (pc == thisPC) break; /* safety: avoid infinite loop */
	}
}

void CmdShow(Debugger &dbg, const std::vector<Token> &args)
{
	if (!args.empty() && args[0].isWord() && !args[0].isEnd())
	{
		/* Show a specific setting */
		size_t nameToks = 0;
		const std::string name = JoinHyphenatedName(args, nameToks);
		std::string val;
		if (SettingFormat(name, val))
		{
			dbg.io().write("%s = %s\n", name.c_str(), val.c_str());
		}
		else
		{
			ScriptError(dbg, "Unknown setting '%s'", name.c_str());
		}
		return;
	}

	/* Show all settings */
	auto &defs = SettingsList();
	for (auto &d : defs)
	{
		std::string val;
		SettingFormat(d.name, val);
		dbg.io().write("%-20.*s = %-10s  %.*s\n",
					   static_cast<int>(d.name.size()), d.name.data(),
					   val.c_str(),
					   static_cast<int>(d.help.size()), d.help.data());
	}
}
