/*
	eth_spec.cpp — see eth_spec.h.
*/

#include "devices/eth_spec.h"

#include <array>
#include <cctype>
#include <charconv>
#include <string>

#include "debugger/duration.h"

namespace
{
bool parsePort(std::string_view s, uint16_t &out)
{
	unsigned v = 0; // mull-ignore: cxx_init_const, an empty text leaves from_chars with an error
	auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
	if (ec != std::errc() || p != s.data() + s.size() || v == 0 || v > 65535) return false;
	out = uint16_t(v);
	return true;
}

bool parseProto(std::string_view &s, bool &udp)
{
	if (s.substr(0, 4) == "tcp:") udp = false;
	else if (s.substr(0, 4) == "udp:") udp = true;
	else return false;
	s.remove_prefix(4);
	return true;
}

bool validIpv4(std::string_view s)
{
	int parts = 0;
	size_t i = 0;
	while (i <= s.size())
	{
		size_t j = s.find('.', i);
		// Mutant let through: substr stops at the end, and a part has 3 characters at most
		if (j == std::string_view::npos) j = s.size(); // mull-ignore: cxx_assign_const, cxx_replace_scalar_call
		unsigned v = 0; // mull-ignore: cxx_init_const, from_chars sets it or is refused
		std::string_view p = s.substr(i, j - i);
		if (p.size() > 3) return false;
		auto [e, ec] = std::from_chars(p.data(), p.data() + p.size(), v);
		if (ec != std::errc() || e != p.data() + p.size() || v > 255) return false;
		parts++;
		i = j + 1;
	}
	return parts == 4;
}
} // namespace

bool parseHostFwd(std::string_view s, HostFwdSpec &out)
{
	HostFwdSpec r;
	if (!parseProto(s, r.udp)) return false;
	// Now "[hostaddr]:hostport-[guestaddr]:guestport".
	const size_t hc = s.find(':');
	if (hc == std::string_view::npos) return false;
	const std::string_view host = s.substr(0, hc);
	if (!host.empty() && !validIpv4(host)) return false;
	r.hostIp = std::string(host);
	s.remove_prefix(hc + 1);
	const size_t dash = s.find('-');
	if (dash == std::string_view::npos) return false;
	if (!parsePort(s.substr(0, dash), r.hostPort)) return false;
	s.remove_prefix(dash + 1);
	const size_t colon = s.rfind(':');
	if (colon == std::string_view::npos) return false;
	const std::string_view ip = s.substr(0, colon);
	if (!ip.empty() && !validIpv4(ip)) return false;
	r.guestIp = std::string(ip);
	if (!parsePort(s.substr(colon + 1), r.guestPort)) return false;
	out = r;
	return true;
}

bool parseNetRedir(std::string_view s, HostFwdSpec &out)
{
	// proto:[HOSTIP:]hostport:guestip:guestport
	HostFwdSpec r;
	if (!parseProto(s, r.udp)) return false;
	std::string_view f[4];
	int n = 0;
	for (;;)
	{
		if (n == 4) return false;
		const size_t c = s.find(':');
		if (c == std::string_view::npos)
		{
			f[n++] = s;
			break;
		}
		f[n++] = s.substr(0, c);
		s.remove_prefix(c + 1);
	}
	if (n < 3) return false;
	int k = 0;
	if (n == 4)
	{
		if (!validIpv4(f[0])) return false; // an explicit host IP may not be empty
		r.hostIp = std::string(f[0]);
		k = 1;
	}
	if (!parsePort(f[k], r.hostPort)) return false;
	if (!validIpv4(f[k + 1])) return false;
	r.guestIp = std::string(f[k + 1]);
	if (!parsePort(f[k + 2], r.guestPort)) return false;
	out = r;
	return true;
}

std::string legacyRedirAllInterfaces(const std::string &spec)
{
	HostFwdSpec f;
	if (!parseNetRedir(spec, f) || !f.hostIp.empty()) return spec;
	return std::string(f.udp ? "udp:" : "tcp:") + "0.0.0.0:" + std::to_string(f.hostPort) + ":" +
		   f.guestIp + ":" + std::to_string(f.guestPort);
}

bool parseMac(std::string_view s, std::array<uint8_t, 6> &out)
{
	if (s.size() != 17) return false;
	std::array<uint8_t, 6> m{};
	for (int i = 0; i < 6; i++)
	{
		const std::string_view p = s.substr(size_t(i) * 3, 2);
		if (i < 5 && s[size_t(i) * 3 + 2] != ':' && s[size_t(i) * 3 + 2] != '-') return false;
		unsigned v = 0; // mull-ignore: cxx_init_const, from_chars sets it or is refused
		auto [e, ec] = std::from_chars(p.data(), p.data() + p.size(), v, 16);
		if (ec != std::errc() || e != p.data() + p.size()) return false;
		m[size_t(i)] = uint8_t(v);
	}
	if (m[0] & 1) return false; // group address cannot be a station address
	out = m;
	return true;
}

bool parseEthLatency(std::string_view s, uint64_t unitsPerSecond, uint64_t &out, std::string &err)
{
	auto fail = [&](const char *why) {
		err = "bad --eth-latency '" + std::string(s) + "' (" + why + "; use e.g. 2ms, 500us, 0)";
		return false;
	};
	if (s == "0" || s == "off" || s == "none")
	{
		out = 0;
		return true;
	}
	size_t digits = 0;
	while (digits < s.size() && s[digits] >= '0' && s[digits] <= '9') digits++;
	const std::string_view unit = s.substr(digits);
	if (digits == 0 || digits > 7) return fail("expected a duration");
	uint64_t units = 0; // mull-ignore: cxx_init_const, set on every path that uses it
	if (unit == "us")
		units = std::stoull(std::string(s.substr(0, digits))) * unitsPerSecond / 1'000'000;
	else if (unit == "ms" || unit == "s")
	{
		if (!ParseDuration(s, unitsPerSecond, units)) return fail("expected a duration");
	}
	else
		return fail("needs a unit: s, ms or us");
	if (units > unitsPerSecond) return fail("at most 1s");
	out = units;
	return true;
}

/* "slirp, hub, none" */
static std::string ethKindNames()
{
	std::string names;
	for (const auto &k : kEthKinds)
		names += (names.empty() ? "" : ", ") + std::string(k.name);
	return names;
}

const EthKindDef *findEthKind(std::string_view name)
{
	for (const auto &k : kEthKinds)
		if (k.name == name) return &k;
	return nullptr;
}

const char *ethKindMissing(EthKind kind)
{
#if !HAVE_SLIRP
	if (kind == EthKind::Slirp)
		return "--eth=slirp is not in this build (it needs libslirp >= 4.9 when built)";
#endif
#if !HAVE_ETH_HUB
	if (kind == EthKind::Hub) return "--eth=hub is not in this build (it needs POSIX sockets)";
#endif
	(void)kind;
	return "";
}

bool parseHubAddress(std::string_view arg, std::string &host, uint16_t &port, std::string &err)
{
	const size_t colon = arg.rfind(':');
	host = std::string(arg.substr(0, colon));
	port = kHubDefaultPort;
	if (arg.empty())
		host = kHubDefaultHost;
	else if (host.empty() || host.find(':') != std::string::npos)
	{
		err =
			"--eth=hub needs HOST[:PORT] (e.g. hub:127.0.0.1:5555), got '" + std::string(arg) + "'";
		return false;
	}
	if (colon != std::string_view::npos && (!parsePort(arg.substr(colon + 1), port) || port == 0))
	{
		err = "bad hub port in '" + std::string(arg) + "' (1..65535)";
		return false;
	}
	return true;
}

bool checkEthSpec(const EthSpec &spec, std::string &err)
{
	const EthKindDef *def = findEthKind(spec.kind);
	if (!def)
	{
		err = "unknown --eth kind '" + spec.kind + "' (" + ethKindNames() + ")";
		return false;
	}
	if (!def->takesAddress && !spec.arg.empty())
	{
		err = "--eth=" + spec.kind + " takes no address ('" + spec.arg + "')";
		return false;
	}
	for (const auto &[key, value] : spec.options)
	{
		if (key == def->option) continue;
		if (def->kind == EthKind::Hub && key == "hostfwd")
			err = "--eth=hub takes no hostfwd: host forwards need slirp";
		else
			err = "unknown --eth=" + spec.kind + " option '" + key + "'" +
				  (def->option.empty() ? " (" + spec.kind + " takes none)"
									   : " (known: " + std::string(def->option) + ")");
		return false;
	}
	std::string host;
	uint16_t port = 0; // mull-ignore: cxx_init_const, only there to be written to
	return def->kind != EthKind::Hub || parseHubAddress(spec.arg, host, port, err);
}

bool parseEthSpec(std::string_view s, EthSpec &out, std::string &err)
{
	EthSpec r;
	if (s.empty())
	{
		err = "empty --eth spec";
		return false;
	}
	size_t comma = s.find(',');
	std::string_view head = s.substr(0, comma);
	const size_t colon = head.find(':');
	r.kind = std::string(head.substr(0, colon));
	if (colon != std::string_view::npos) r.arg = std::string(head.substr(colon + 1));
	if (r.kind.empty())
	{
		err = "--eth needs a kind (" + ethKindNames() + ")";
		return false;
	}
	while (comma != std::string_view::npos)
	{
		s.remove_prefix(comma + 1);
		comma = s.find(',');
		const std::string_view opt = s.substr(0, comma);
		const size_t eq = opt.find('=');
		if (eq == std::string_view::npos || eq == 0 || eq + 1 == opt.size())
		{
			err = "bad --eth option '" + std::string(opt) + "' (expected key=value)";
			return false;
		}
		const std::string key(opt.substr(0, eq)), val(opt.substr(eq + 1));
		if (key == "hostfwd")
		{
			HostFwdSpec f;
			if (!parseHostFwd(val, f))
			{
				err = "bad hostfwd '" + val + "' (expected tcp::HOSTPORT-GUESTIP:GUESTPORT)";
				return false;
			}
			r.hostfwds.push_back(f);
		}
		// only hostfwd may repeat: a second value of anything else would be dropped
		for (const auto &seen : r.options)
			if (seen.first == key && key != "hostfwd")
			{
				err = "--eth option '" + key + "' is given twice";
				return false;
			}
		r.options.emplace_back(key, val);
	}
	out = std::move(r);
	return true;
}
