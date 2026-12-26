/*
	guest_log_format.cpp — printf-style formatting of guest log messages (see guest_log_format.h)
*/
#include "core/guest_log_format.h"

#include <algorithm>
#include <string_view>
#include <cstdio>

namespace
{
/* Copies the digits at fmt[i], three at most (guest-controlled:
   "%.2000000000x" stalls the host for seconds) */
void CopyDigits(const std::string &fmt, size_t &i, char (&fmtspec)[16], int &fpos)
{
	for (int n = 0; i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9'; i++)
		if (n++ < 3) fmtspec[fpos++] = fmt[i];
}

/* Copies flags, width and precision, in that order as C has them, leaving i on
   what follows; returns the length written.  A flag counts once. */
int CopySpec(const std::string &fmt, size_t &i, char (&fmtspec)[16])
{
	int fpos = 0;
	fmtspec[fpos++] = '%';
	for (; i < fmt.size() && std::string_view("-+ #0").find(fmt[i]) != std::string_view::npos; i++)
		if (std::string_view(fmtspec, fpos).find(fmt[i]) == std::string_view::npos)
			fmtspec[fpos++] = fmt[i];
	CopyDigits(fmt, i, fmtspec, fpos);
	if (i < fmt.size() && fmt[i] == '.')
	{
		fmtspec[fpos++] = fmt[i++];
		CopyDigits(fmt, i, fmtspec, fpos);
	}
	return fpos;
}

/* C defines '#' for x and X only, and '+' and ' ' for d only */
void DropFlag(char (&fmtspec)[16], int &fpos, char flag)
{
	fpos = static_cast<int>(std::remove(fmtspec, fmtspec + fpos, flag) - fmtspec);
}

/* One of x, X, u and d */
std::string FormatNumber(char conv, uint32_t val, char (&fmtspec)[16], int fpos)
{
	char numbuf[20];
	if (conv == 'u' || conv == 'd') DropFlag(fmtspec, fpos, '#');
	if (conv != 'd')
	{
		DropFlag(fmtspec, fpos, '+');
		DropFlag(fmtspec, fpos, ' ');
	}
	numbuf[0] = '\0';
	fmtspec[fpos++] = conv;
	fmtspec[fpos] = '\0';
	if (conv == 'd') // mull-ignore: cxx_eq_to_ne, a variadic call passes the same bits
		snprintf(numbuf, sizeof(numbuf), fmtspec, static_cast<int32_t>(val));
	else
		snprintf(numbuf, sizeof(numbuf), fmtspec, val);
	return numbuf;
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
				out += FormatNumber(fmt[i], val, fmtspec, fpos);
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

