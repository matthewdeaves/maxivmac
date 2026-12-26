/*
	eth_factory — create an EthernetBackend from a --eth spec string.

	The kinds are the rows of kEthKinds (eth_spec.h); a new one adds a row there
	and a case in makeBackend().
*/
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "devices/eth_backend.h"

// `spec` empty means "default": slirp when built in, else none.
// `redirs` are --net-redir specs, applied to backends that support host
// forwards.  On an unknown or malformed spec it reports it, marks start-up as
// failed and returns an EthNull, so the adapter still appears (cable out).
std::unique_ptr<EthernetBackend> CreateEthBackend(const std::string &spec,
												   const std::vector<std::string> &redirs);
