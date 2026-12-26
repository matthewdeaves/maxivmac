/*
	diag.cpp — Diagnostic trace subsystem implementation.
*/

#include "core/diag.h"
#include "debugger/debugger.h"

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace
{

/* Single source of truth: the tag. CLI name = lowercase(tag). */
constexpr const char *kTags[] = {
	"EXTFS", "CLIP", "SER", "NET", "SLIP", "VID", "INIT", "CACHE", "SCSI",
};

static_assert(sizeof(kTags) / sizeof(kTags[0]) == static_cast<size_t>(DiagSubsystem::kCount));

} // namespace

const char *DiagConfig::tag(DiagSubsystem s)
{
	return kTags[static_cast<size_t>(s)];
}

bool DiagConfig::fromName(const char *name, DiagSubsystem &out)
{
	for (size_t i = 0; i < static_cast<size_t>(DiagSubsystem::kCount); ++i)
	{
		if (strcasecmp(name, kTags[i]) == 0)
		{
			out = static_cast<DiagSubsystem>(i);
			return true;
		}
	}
	return false;
}

std::string DiagNames()
{
	std::string names;
	for (const char *tag : kTags)
	{
		if (!names.empty()) names += ',';
		for (const char *c = tag; *c; ++c)
			names += static_cast<char>(std::tolower(static_cast<unsigned char>(*c)));
	}
	return names;
}

bool ApplyDiagList(DiagConfig &diag, std::string_view list, std::string &err)
{
	if (list == "all")
	{
		diag.setAll(true);
		return true;
	}
	for (size_t pos = 0; pos < list.size();)
	{
		const size_t comma = std::min(list.find(',', pos), list.size());
		const std::string name(list.substr(pos, comma - pos));
		DiagSubsystem s;
		if (!DiagConfig::fromName(name.c_str(), s))
		{
			err = "unknown diag subsystem '" + name + "' (all, or " + DiagNames() + ")";
			return false;
		}
		diag.set(s, true);
		pos = comma + 1;
	}
	return true;
}

static DiagConfig s_diag;

DiagConfig &Diag()
{
	return s_diag;
}

void DiagPrintf(DiagSubsystem s, const char *fmt, ...)
{
	std::va_list ap;
	va_start(ap, fmt);

	char buf[2048];
	std::vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	dbg_printf("[%s] %s", DiagConfig::tag(s), buf);
}
