// Script commands — public declarations for wait/timeout/fail.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using ScaledCycleCount = uint64_t;

// Check all scriptOwned breakpoints for timeout expiry.
// Called from the tick handler (60 Hz).
void CheckScriptTimeouts();

// Scheduler units per second of emulated time for the running machine.
// One unit is 1/kCycleScale (1/64) of a 68000 clock cycle, so a Mac Plus
// (7.8336 MHz) runs 501,350,400 units per emulated second.  All raw
// numbers in script commands (wait budgets, `set default-timeout`) are in
// these units; "5s" / "500ms" suffixes are converted with this rate.
uint64_t ScriptUnitsPerSecond();

// SettingFormat() as `show` and `set` print it: a time also in seconds.
bool ShownSetting(std::string_view name, std::string &out);

// `log "message"`: print the message with the emulated time.
struct Token;
void ScriptLogMessage(class Debugger &dbg, const std::vector<Token> &args);

// Failure messages name the failing command; a text handler running outside
// any script line sets this (empty = use the script line being executed).
void ScriptSetOriginOverride(const std::string &origin);
// "file:line: command" of a script line.
struct ScriptLine;
std::string ScriptLineOrigin(const ScriptLine &line);
// "  at origin" and the text the guest drew last: where a failing script stood.
void ScriptPrintFailureContext(class Debugger &dbg, const std::string &origin);
// Where the last launch, exittoshell or shutdown was written.
const std::string &ScriptGuestCmdOrigin();

// Default timeout budget for wait commands, in scheduler units
// (setting "default-timeout"; 0 = infinite).
ScaledCycleCount ScriptDefaultTimeout();

struct Token;
struct ScreenMatcher;

// Longer times are read as this: decades, and "now plus this" cannot wrap round.
inline constexpr uint64_t kLongestScriptTime = uint64_t{1} << 60;

/* ParseDurationTokens() with this machine's second and guest tick. */
bool ParseScriptTime(const std::vector<Token> &args, size_t idx, uint64_t &out, size_t &used);
/* The same where 0 means nothing (`wait for`, `hold`, `recent`): 0, `off` and
   `none` are refused.  False after reporting; `what` names the time. */
bool ParsePositiveTime(Debugger &dbg, const std::vector<Token> &args, size_t idx, uint64_t &out,
					   size_t &used, const char *what);

/* The match percentage written after a picture, at args[idx] (not the end). */
bool ParseScreenPercent(Debugger &dbg, const std::vector<Token> &args, size_t &idx,
						ScreenMatcher &matcher);

/* The address a break or wait argument names: a number, or a symbol or trap
   name.  False after "Cannot resolve". */
bool ResolveTarget(Debugger &dbg, const Token &target, uint32_t &addr, uint16_t &trapWord,
				   uint16_t &subtrapSel);
