/*
	eth_factory.cpp — see eth_factory.h.
*/

#include "devices/eth_factory.h"
#include "core/exit_status.h"

#include <cstdio>
#include <cstdlib>

#include "devices/eth_null.h"
#include "devices/eth_spec.h"
#if HAVE_SLIRP
#include "devices/eth_slirp.h"
#endif
#if HAVE_ETH_HUB
#include "devices/eth_hub.h"
#include "devices/eth_hub_auth.h"
#endif

namespace
{
// The network asked for cannot be had: carry on unplugged, and let the shell
// decide whether that ends the run.
std::unique_ptr<EthernetBackend> noNetwork(const std::string &why)
{
	g_startupFailed = true;
	fprintf(stderr, "[ETH] %s; using no network\n", why.c_str());
	return std::make_unique<EthNull>();
}

#if HAVE_SLIRP
std::unique_ptr<EthernetBackend> makeSlirp(const EthSpec &spec,
										   const std::vector<HostFwdSpec> &extra)
{
	auto e = std::make_unique<EthSlirp>();
	auto fwd = [&](const HostFwdSpec &f) {
		if (!e->addHostFwd(f.udp, f.hostIp.c_str(), f.hostPort, f.guestIp.c_str(), f.guestPort))
		{
			g_startupFailed = true;
			fprintf(stderr,
					"[ETH] host forward %s:%s:%u -> %s:%u failed (port already in use, e.g. by "
					"another DaynaPORT or emulator with the same forward?)\n",
					f.udp ? "udp" : "tcp", f.hostIp.empty() ? "127.0.0.1" : f.hostIp.c_str(),
					f.hostPort, f.guestIp.empty() ? "guest" : f.guestIp.c_str(), f.guestPort);
		}
	};
	for (const auto &f : spec.hostfwds) fwd(f);
	for (const auto &f : extra) fwd(f);
	return e;
}
#endif

#if HAVE_ETH_HUB
std::unique_ptr<EthernetBackend> makeHub(const EthSpec &spec, const std::vector<HostFwdSpec> &extra)
{
	if (!extra.empty())
		fprintf(stderr, "[ETH] hub: --net-redir forwards go to the SLIP line, not to the hub\n");
	std::string err;
	EthHub::Options opt;
	std::string keyPath;
	for (const auto &[k, v] : spec.options)
		if (k == "key" && keyPath.empty()) keyPath = v;
	if (keyPath.empty())
		if (const char *env = std::getenv("MAXIVMAC_HUB_KEY_FILE")) keyPath = env;
	if (!keyPath.empty() && !loadHubKey(keyPath, opt.key, err))
	{
		return noNetwork(err);
	}
	auto h = EthHub::create(spec.arg, err, std::move(opt));
	if (!h) return noNetwork(err);
	return h;
}
#endif

// The backend of a checked spec that this build has.
std::unique_ptr<EthernetBackend> makeBackend(EthKind kind, [[maybe_unused]] const EthSpec &spec,
											 [[maybe_unused]] const std::vector<HostFwdSpec> &extra)
{
	switch (kind)
	{
	case EthKind::Slirp:
#if HAVE_SLIRP
		return makeSlirp(spec, extra);
#else
		break;
#endif
	case EthKind::Hub:
#if HAVE_ETH_HUB
		return makeHub(spec, extra);
#else
		break;
#endif
	case EthKind::None:
		break;
	}
	return std::make_unique<EthNull>();
}
} // namespace

std::unique_ptr<EthernetBackend> CreateEthBackend(const std::string &spec,
												   const std::vector<std::string> &redirs)
{
	std::string s = spec;
#if HAVE_SLIRP
	if (s.empty()) s = "slirp";
#else
	if (s.empty()) s = "none";
#endif
	EthSpec es;
	std::string err;
	if (!parseEthSpec(s, es, err) || !checkEthSpec(es, err)) return noNetwork(err);
	const EthKind kind = findEthKind(es.kind)->kind;
	if (*ethKindMissing(kind)) return noNetwork(ethKindMissing(kind));
	std::vector<HostFwdSpec> extra;
	for (const auto &r : redirs)
	{
		HostFwdSpec f;
		if (parseNetRedir(r, f)) extra.push_back(f);
		else return noNetwork("bad --net-redir '" + r + "'");
	}
	fprintf(stderr, "[ETH] backend: %s\n", es.kind.c_str());
	return makeBackend(kind, es, extra);
}
