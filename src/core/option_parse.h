/*
	option_parse.h

	The values that both the command line and a .mac file can give, and the
	command line's numbers: one reading of each, which takes the whole text or
	nothing.
*/

#pragma once

#include <cctype>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

// The --serial-a/-b modes: --help, the check, the message and the factory.
enum class SerialKind
{
	Loopback,
	File,
	Pty,
	Slip
};
struct SerialMode
{
	SerialKind kind;
	std::string_view name; // the whole value; "file:" is followed by its paths
	std::string_view form; // as --help and errors show it
};
inline constexpr SerialMode kSerialModes[] = {
	{SerialKind::Loopback, "loopback", "loopback"},
	{SerialKind::File, "file:", "file:tx=PATH[,rx=PATH]"},
	{SerialKind::Pty, "pty", "pty"},
	{SerialKind::Slip, "slip", "slip"},
};

inline const SerialMode *FindSerialMode(std::string_view mode)
{
	for (const auto &m : kSerialModes)
		if (m.kind == SerialKind::File ? mode.starts_with(m.name) : mode == m.name) return &m;
	return nullptr;
}

inline std::string SerialModeForms()
{
	std::string forms;
	for (const auto &m : kSerialModes)
		forms += (forms.empty() ? "" : ", ") + std::string(m.form);
	return forms;
}

// Why this build cannot serve a mode; empty if it can.
inline const char *SerialModeMissing(SerialKind kind)
{
#ifdef _WIN32
	if (kind == SerialKind::Pty) return "Windows has no pty";
#endif
#if !HAVE_SLIRP
	if (kind == SerialKind::Slip) return "this build has no libslirp >= 4.9, so no SLIP";
#endif
	(void)kind;
	return "";
}

// A whole decimal number in [lo, hi].
inline bool ParseWholeNumber(std::string_view s, uint64_t lo, uint64_t hi, uint64_t &out)
{
	uint64_t v = 0; // mull-ignore: cxx_init_const, from_chars sets it or is refused
	const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
	if (ec != std::errc() || end != s.data() + s.size() || v < lo || v > hi)
		return false;
	out = v;
	return true;
}

static constexpr uint64_t kMaxRamMB = 128;
static constexpr uint64_t kBytesPerMB = uint64_t{1024} * 1024;

// "4M", "4096K"; with allowBare also a number of MB (up to 128) or of bytes.
// RAM is given in whole megabytes.
inline bool ParseRamMB(std::string_view s, bool allowBare, uint32_t &mb, std::string &err)
{
	uint64_t unit = 0;
	// without the empty() guards an empty value would be read before its start, which no test can
	// see
	if (!s.empty() && (s.back() == 'M' || s.back() == 'm')) // mull-ignore: cxx_replace_scalar_call
		unit = kBytesPerMB; // mull-ignore: cxx_replace_scalar_call
	if (!s.empty() && (s.back() == 'K' || s.back() == 'k')) // mull-ignore: cxx_replace_scalar_call
		unit = 1024; // mull-ignore: cxx_replace_scalar_call
	const std::string_view digits = unit ? s.substr(0, s.size() - 1) : s;
	uint64_t n = 0; // mull-ignore: cxx_init_const, set by the parser or not used
	if (!ParseWholeNumber(digits, 1, kMaxRamMB * kBytesPerMB, n) || (!unit && !allowBare))
	{
		err = "bad RAM size '" + std::string(s) + "' (1M to 128M, e.g. 4M)";
		return false;
	}
	if (!unit) unit = n <= kMaxRamMB ? kBytesPerMB : 1;
	const uint64_t bytes = n * unit;
	if (bytes % (kBytesPerMB) != 0 || bytes > kMaxRamMB * kBytesPerMB)
	{
		err = "bad RAM size '" + std::string(s) +
			  "' (1M to 128M in whole megabytes; sub-MB sizes are not supported)";
		return false;
	}
	mb = static_cast<uint32_t>(bytes / (kBytesPerMB));
	return true;
}

// 0..5 or 1x..32x; "max" or 255 is unthrottled.
inline bool ParseSpeed(std::string_view s, int &out, std::string &err)
{
	std::string lower;
	for (char c : s)
		lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	static constexpr std::string_view kNames[] = {"1x", "2x", "4x", "8x", "16x", "32x"};
	for (int i = 0; i < 6; ++i) // mull-ignore: cxx_lt_to_le, only a sanitizer sees one past the end
		if (lower == kNames[i])
		{
			out = i;
			return true;
		}
	uint64_t n = 0; // mull-ignore: cxx_init_const, set by the parser or not used
	if (lower == "max" || lower == "255")
		out = 255;
	else if (ParseWholeNumber(lower, 0, 5, n))
		out = static_cast<int>(n);
	else
	{
		err = "bad speed '" + std::string(s) + "' (0 to 5, 1x to 32x, or max)";
		return false;
	}
	return true;
}

// "WxH" or "WxHxD"; depth comes back as log2 of the bits, or unchanged.
inline bool ParseScreen(std::string_view s, uint16_t &w, uint16_t &h, uint8_t &depth,
						std::string &err)
{
	const std::string bad = "bad screen '" + std::string(s) + "' (WxH or WxHxD, e.g. 640x480x8)";
	const size_t x1 = s.find('x');
	const size_t x2 = x1 == std::string_view::npos ? x1 : s.find('x', x1 + 1);
	// Mutant let through: tw and th are set or the text is refused
	uint64_t tw = 0, th = 0, td = 0; // mull-ignore: cxx_init_const
	if (x1 == std::string_view::npos || !ParseWholeNumber(s.substr(0, x1), 1, 4096, tw) ||
		!ParseWholeNumber(s.substr(x1 + 1, x2 - x1 - 1), 1, 4096, th) ||
		(x2 != std::string_view::npos && !ParseWholeNumber(s.substr(x2 + 1), 1, 32, td)))
	{
		err = bad;
		return false;
	}
	if (td & (td - 1))
	{
		err = "bad bit depth in '" + std::string(s) + "' (1, 2, 4, 8, 16 or 32)";
		return false;
	}
	w = static_cast<uint16_t>(tw);
	h = static_cast<uint16_t>(th);
	if (td)
	{
		depth = 0;
		for (; td > 1; td >>= 1)
			++depth;
	}
	return true;
}

// The part of --serial-a=file:... after "file:": "tx=PATH[,rx=PATH]", each once.
inline bool ParseSerialFileSpec(std::string_view s, std::string &tx, std::string &rx,
								std::string &err)
{
	const std::string bad = "bad serial mode 'file:" + std::string(s) +
							"' (file:tx=PATH[,rx=PATH], each once)";
	tx.clear();
	rx.clear();
	for (bool more = true; more;)
	{
		const size_t comma = s.find(',');
		const std::string_view part = s.substr(0, comma);
		std::string *to = part.starts_with("tx=") ? &tx : part.starts_with("rx=") ? &rx : nullptr;
		if (!to || !to->empty() || part.size() == 3)
		{
			err = bad;
			return false;
		}
		*to = part.substr(3);
		more = comma != std::string_view::npos;
		if (more) s.remove_prefix(comma + 1);
	}
	return true;
}

struct ScsiSpec
{
	std::string type; // "", "none" or "daynaport"
	bool multiFrame = false;
};

// The value of --scsiN= and scsiN =: "daynaport[,multiframe]" or "none".
inline bool ParseScsiSpec(std::string_view s, ScsiSpec &out, std::string &err)
{
	const size_t comma = s.find(',');
	out.type = std::string(s.substr(0, comma));
	out.multiFrame = comma != std::string_view::npos && s.substr(comma + 1) == "multiframe";
	const bool known = out.type == "daynaport" ? (comma == std::string_view::npos || out.multiFrame)
											   : (s.empty() || s == "none");
	if (!known)
		err = "unknown SCSI target '" + std::string(s) + "' (daynaport[,multiframe] or none)";
	return known;
}
