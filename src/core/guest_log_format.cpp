/*
	guest_log_format.cpp — printf-style formatting of guest log messages (see guest_log_format.h)
*/
#include "core/guest_log_format.h"

#include <string_view>
#include <cstdio>

namespace
{
/* Copies the flags, width and precision at fmt[i] into fmtspec, leaving i on
   what follows them; returns the length written */
int CopySpec(const std::string &fmt, size_t &i, char (&fmtspec)[16])
{
	/* consume optional flags/width/precision (e.g. "02", "-8") */
	int fpos = 0;
	int digitRun = 0; /* guest-controlled: "%.2000000000x" stalls the host for seconds */
	fmtspec[fpos++] = '%';
	// Mutant let through: at the end stands a 0, which is in no list
	while (i < fmt.size() && /* mull-ignore: cxx_lt_to_le */
		   std::string_view("-+ #.0123456789").find(fmt[i]) != std::string_view::npos)
	{
		/* A '0' before any width digit is the zero-pad flag, not part of the
		   number ("%010x" is width 10); a number may have up to 3 digits (<=999). */
		const bool isDigit = fmt[i] >= '0' && fmt[i] <= '9';
		const bool isFlag = fmt[i] == '0' && digitRun == 0;
		if (isDigit && !isFlag) digitRun++;
		else if (!isDigit) digitRun = 0;
		if (fpos < 12 && digitRun <= 3) fmtspec[fpos++] = fmt[i];
		i++;
	}
	return fpos;
}
} // namespace

// Over STYLE.md's function length limit: one scan of the format string, whose
// bounds checks all depend on the same index and argument counter.
std::string formatGuestLog(const std::string &fmt, const uint32_t args[7],
						   const GuestStringReader &rd)
{
	std::string out;
	out.reserve(fmt.size() * 2); // mull-ignore: cxx_replace_scalar_call, cxx_mul_to_div, capacity
	int argIdx = 0;
	char numbuf[20];

	for (size_t i = 0; i < fmt.size(); i++)
	{
		if (fmt[i] != '%')
		{
			out.push_back(fmt[i]);
			continue;
		}
		/* look at next char(s) */
		i++;
		if (i >= fmt.size()) break;

		if (fmt[i] == '%')
		{
			out.push_back('%');
			continue;
		}

		char fmtspec[16];
		int fpos = CopySpec(fmt, i, fmtspec);
		if (i >= fmt.size()) break;

		/* consume optional 'l' prefix */
		if (fmt[i] == 'l' && i + 1 < fmt.size()) i++;

		if (argIdx > 5)
		{
			out += "<?>";
			continue;
		}
		uint32_t val = args[argIdx + 1]; /* args[1..6] = p1..p6 */
		argIdx++;

		switch (fmt[i])
		{
			case 'x':
			case 'X':
			case 'u':
			case 'd':
				fmtspec[fpos++] = fmt[i];
				fmtspec[fpos] = '\0';
				if (fmt[i] == 'd') // mull-ignore: cxx_eq_to_ne, a variadic call passes the same bits
					snprintf(numbuf, sizeof(numbuf), fmtspec, static_cast<int32_t>(val));
				else
					snprintf(numbuf, sizeof(numbuf), fmtspec, val);
				out += numbuf;
				break;
			case 's':
				out += rd.cstr(val);
				break;
			case 'S':
				out += rd.pstr(val);
				break;
			default:
				out.push_back('%');
				out.push_back(fmt[i]);
				break;
		}
	}
	return out;
}

