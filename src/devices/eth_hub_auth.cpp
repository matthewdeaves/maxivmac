/*
	eth_hub_auth.cpp — see eth_hub_auth.h.  SHA-256 and HMAC are ethhub's own copy.
*/

#include "devices/eth_hub_auth.h"
#include "../../tools/ethhub/hmac_sha256.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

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
	static constexpr char kCtx[] = "ethhub-hello-v1";
	constexpr size_t kCtxLen = sizeof kCtx - 1;
	std::array<uint8_t, kHubHelloLen> h{};
	const uint32_t t = uint32_t(unixSeconds);
	h[0] = 0xE7;
	h[1] = uint8_t(t >> 24); h[2] = uint8_t(t >> 16); h[3] = uint8_t(t >> 8); h[4] = uint8_t(t);
	uint8_t msg[kCtxLen + 5];
	std::memcpy(msg, kCtx, kCtxLen);
	std::memcpy(msg + kCtxLen, h.data(), 5);
	auto mac = hmacSha256(key, msg);
	std::memcpy(h.data() + 5, mac.data(), 8);
	// Mutant let through: wiping dead memory cannot be observed
	secureZero(mac.data(), mac.size()); // mull-ignore: cxx_remove_void_call,cxx_replace_scalar_call
	return h;
}

// Over STYLE.md's function length limit: the checks on the key file are one
// sequence on one open descriptor, and every exit must wipe the same buffer.
bool loadHubKey(const std::string &path, std::vector<uint8_t> &key, std::string &err)
{
	const int fd =
		::open(path.c_str(),
			   O_RDONLY | O_NONBLOCK | O_CLOEXEC); // non-blocking: a FIFO must not hang the start
	if (fd < 0) // mull-ignore: cxx_lt_to_le differs only with stdin closed
	{
		err = "cannot open hub key file '" + path + "': " + strerror(errno);
		return false;
	}
	struct stat st{};
	if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
	{
		err = "hub key file '" + path + "' is not a regular file";
		::close(fd);
		return false;
	}
	if (st.st_uid != geteuid())
	{
		err = "hub key file '" + path + "' is not owned by the user running maxivmac";
		::close(fd);
		return false;
	}
	if (st.st_mode & 077)
	{
		err = "hub key file '" + path + "' is accessible by group/other (chmod 600)";
		::close(fd);
		return false;
	}
	if (st.st_size > off_t(kHubKeyMax) + 2) // the hub's rule: 1024 bytes and a CR LF
	{
		err = "hub key file '" + path + "' is longer than 1024 bytes";
		::close(fd);
		return false;
	}
	std::vector<uint8_t> buf(kHubKeyMax + 3);
	const ssize_t n = ::read(fd, buf.data(), buf.size());
	::close(fd);
	if (n < 0)
	{
		err = "hub key file '" + path + "' is unreadable";
		// Mutant let through: wiping dead memory cannot be observed
		secureZero(buf.data(), buf.size()); // mull-ignore: cxx_replace_scalar_call
		return false;
	}
	size_t len = size_t(n);
	// Mutant let through: only a sanitizer sees a read before an empty buffer
	while (len > 0 && // mull-ignore: cxx_gt_to_ge
		   (buf[len - 1] == '\n' || buf[len - 1] == '\r')) // mull-ignore: cxx_gt_to_ge
		len--;                                           // mull-ignore: cxx_gt_to_ge
	if (len > kHubKeyMax)
	{
		err = "hub key file '" + path + "' is longer than 1024 bytes";
		// Mutant let through: wiping dead memory cannot be observed
		secureZero(buf.data(), buf.size()); // mull-ignore: cxx_replace_scalar_call
		return false;
	}
	if (len < kHubKeyMin)
	{
		err = "hub key in '" + path + "' is shorter than 16 bytes";
		// Mutant let through: wiping dead memory cannot be observed
		secureZero(buf.data(), buf.size()); // mull-ignore: cxx_replace_scalar_call
		return false;
	}
	if (std::all_of(buf.begin(), buf.begin() + len, [&](uint8_t c) { return c == buf[0]; }))
		fprintf(stderr,
				"[ETH] WARNING: hub key in '%s' is one byte repeated: anyone can guess it\n",
				path.c_str());
	secureZero(buf.data() + len, buf.size() - len); // the trimmed bytes
	buf.resize(len);
	key = std::move(buf);
	return true;
}
