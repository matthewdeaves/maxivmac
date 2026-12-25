/*
	scsi_factory.cpp — see scsi_factory.h.
*/

#include "devices/scsi_factory.h"

#include <cstdio>
#include <random>

#include "core/exit_status.h"
#include "core/option_parse.h"
#include "devices/eth_factory.h"
#include "devices/eth_latency.h"
#include "devices/eth_spec.h"
#include "devices/scsi_daynaport.h"

// Over STYLE.md's function length limit: a flat list of the device types, each
// parsing its own options and returning its own error.
std::unique_ptr<scsi::ScsiTarget> CreateScsiTarget(const std::string &typeSpec, int id,
													const ScsiTargetOptions &opt)
{
	ScsiSpec spec;
	std::string specErr;
	if (!ParseScsiSpec(typeSpec, spec, specErr))
	{
		fprintf(stderr, "[SCSI] ID %d: %s\n", id, specErr.c_str());
		return nullptr;
	}
	if (spec.type == "daynaport")
	{
		DaynaPortTarget::Options topt;
		topt.multiFrame = spec.multiFrame;
		DaynaPortTarget::Mac mac = DaynaPortTarget::kDefaultMac;
		if (!opt.ethMac.empty() && !parseMac(opt.ethMac, mac))
		{
			fprintf(stderr, "[SCSI] bad --eth-mac '%s' (need a unicast xx:xx:xx:xx:xx:xx)\n",
					opt.ethMac.c_str());
			g_startupFailed = true;
			return nullptr;
		}
		std::string ethSpec = opt.eth;
		if (ethSpec.empty() && opt.unattended)
		{
			ethSpec = "none";
			fprintf(stderr,
					"[SCSI] ID %d: headless/script run without --eth: link down (--eth=slirp for a "
					"live link)\n",
					id);
		}
		auto eth = CreateEthBackend(ethSpec, opt.redirs);
		if (eth->sharesLan() && opt.ethMac.empty())
		{
			// Every emulator on a shared hub would otherwise be 02:6d:78:76:6d:01
			// and the hub would silently swap their traffic.  Pick the last three
			// octets at random (24 bits: collisions among a handful of emulators
			// are negligible) and say so; --eth-mac makes it repeatable.
			std::random_device rd;
			const uint32_t r = rd();
			mac = {0x02, 0x6D, 0x78, uint8_t(r >> 16), uint8_t(r >> 8), uint8_t(r)};
			fprintf(stderr,
					"[SCSI] ID %d: shared LAN and no --eth-mac: random MAC "
					"%02x:%02x:%02x:%02x:%02x:%02x\n",
					id, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
		}
		if (opt.clock && opt.clockUnitsPerSecond)
		{
			uint64_t lat = 0;
			std::string err;
			if (!parseEthLatency(opt.ethLatency.empty() ? kDefaultEthLatency : opt.ethLatency,
								 opt.clockUnitsPerSecond, lat, err))
			{
				fprintf(stderr, "[SCSI] ID %d: %s\n", id, err.c_str());
				g_startupFailed = true;
				return nullptr;
			}
			if (lat)
			{
				fprintf(
					stderr,
					"[SCSI] ID %d: received frames held for %s of emulated time (--eth-latency)\n",
					id, opt.ethLatency.empty() ? kDefaultEthLatency : opt.ethLatency.c_str());
				eth = std::make_unique<EthLatency>(std::move(eth), opt.clock, lat);
			}
		}
		fprintf(
			stderr,
			"[SCSI] ID %d: DaynaPORT SCSI/Link, MAC %02x:%02x:%02x:%02x:%02x:%02x, backend %s\n",
			id, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], eth->name());
		return std::make_unique<DaynaPortTarget>(std::move(eth), mac, topt);
	}
	return nullptr;
}
