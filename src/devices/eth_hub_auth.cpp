/*
	eth_hub_auth.cpp — see eth_hub_auth.h.  SHA-256, the key file rules and the hello are
	ethhub's: tools/ethhub/hub_key.h.
*/

#include "devices/eth_hub_auth.h"
#include "../../tools/ethhub/hub_key.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <unistd.h>

static_assert(kHubHelloLen == HUB_HELLO_LEN && kHubKeyMin == HUB_KEY_MIN &&
			  kHubKeyMax == HUB_KEY_MAX);

void secureZero(void *p, size_t n)
{
	secure_zero(p, n);
}

std::array<uint8_t, 32> hmacSha256(std::span<const uint8_t> key, std::span<const uint8_t> msg)
{
	HmacKey hk;
	hmac_key_setup(&hk, key.data(), key.size());
	std::array<uint8_t, 32> out{};
	hmac_fast(&hk, msg.data(), msg.size(), out.data());
	// Mutant let through: wiping dead memory cannot be observed
	secureZero(&hk, sizeof hk); // mull-ignore: cxx_remove_void_call
	return out;
}

std::array<uint8_t, kHubHelloLen> makeHubHello(std::span<const uint8_t> key, uint64_t unixSeconds)
{
	HmacKey hk;
	hmac_key_setup(&hk, key.data(), key.size());
	std::array<uint8_t, kHubHelloLen> h{};
	hub_hello_fill(&hk, uint32_t(unixSeconds), h.data());
	// Mutant let through: wiping dead memory cannot be observed
	secureZero(&hk, sizeof hk); // mull-ignore: cxx_remove_void_call
	return h;
}

bool loadHubKey(const std::string &path, std::vector<uint8_t> &key, std::string &err)
{
	std::vector<uint8_t> buf(HUB_KEY_BUF);
	size_t len = 0;
	if (const char *fault = hub_key_load(path.c_str(), geteuid(), buf.data(), &len))
	{
		const std::string why = errno ? std::string(": ") + strerror(errno) : "";
		err = "hub key file '" + path + "' " + fault + why;
		return false;
	}
	if (hub_key_is_one_byte_repeated(buf.data(), len))
		fprintf(stderr,
				"[ETH] WARNING: hub key in '%s' is one byte repeated: anyone can guess it\n",
				path.c_str());
	buf.resize(len);
	key = std::move(buf);
	return true;
}
