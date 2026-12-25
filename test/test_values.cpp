// The edges of what the fork reads: numbers, sizes, times and addresses from the
// command line, a .mac file or a script; and the key handling shared with ethhub.
#include <doctest/doctest.h>

#include "core/option_parse.h"
#include "debugger/cmd_parser.h"
#include "debugger/duration.h"
#include "debugger/settings.h"
#include "devices/eth_hub.h"
#include "devices/eth_hub_auth.h"
#include "devices/eth_spec.h"
#include "../tools/ethhub/hmac_sha256.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace
{
// `text` without what follows its first `n` characters, which stays behind it in memory.
std::string_view head(const char *text, size_t n)
{
	return std::string_view(text).substr(0, n);
}
} // namespace

TEST_CASE("values: a number is the whole text it is given, and no more")
{
	uint64_t n = 7;
	CHECK(ParseWholeNumber(head("1234", 2), 0, 100, n));
	CHECK(n == 12);
	CHECK_FALSE(ParseWholeNumber("", 0, 100, n));
	CHECK(n == 12);
}

TEST_CASE("values: RAM sizes")
{
	const std::pair<const char *, uint32_t> good[] = {
		{"1M", 1}, {"4m", 4}, {"128M", 128}, {"1024K", 1}, {"2048k", 2}};
	const std::pair<const char *, uint32_t> bare[] = {
		{"4", 4}, {"128", 128}, {"1048576", 1}, {"2097152", 2}, {"134217728", 128}};
	uint32_t mb = 0;
	std::string err;
	for (const auto &[text, want] : good)
	{
		CAPTURE(text);
		CHECK(ParseRamMB(text, false, mb, err));
		CHECK(mb == want);
	}
	for (const auto &[text, want] : bare)
	{
		CAPTURE(text);
		CHECK_FALSE(ParseRamMB(text, false, mb, err));
		CHECK(ParseRamMB(text, true, mb, err));
		CHECK(mb == want);
	}
	for (const char *text : {"", "M", "0M", "129M", "1536K", "129", "134217729", "4G"})
	{
		CAPTURE(text);
		CHECK_FALSE(ParseRamMB(text, true, mb, err));
		CHECK(err.find("bad RAM size") == 0);
	}
}

TEST_CASE("values: speed and screen")
{
	std::string err;
	int speed = -1;
	const std::pair<const char *, int> speeds[] = {
		{"0", 0}, {"5", 5}, {"1x", 0}, {"32X", 5}, {"max", 255}, {"255", 255}};
	for (const auto &[text, want] : speeds)
	{
		CAPTURE(text);
		CHECK(ParseSpeed(text, speed, err));
		CHECK(speed == want);
	}
	CHECK_FALSE(ParseSpeed("6", speed, err));

	uint16_t w = 0, h = 0;
	uint8_t depth = 9;
	CHECK(ParseScreen("640x480", w, h, depth, err));
	CHECK(w == 640);
	CHECK(h == 480);
	CHECK(depth == 9); // none given: left alone
	CHECK(ParseScreen("4096x4096x1", w, h, depth, err));
	CHECK(depth == 0);
	CHECK(ParseScreen("1x1x32", w, h, depth, err));
	CHECK(depth == 5);
	CHECK_FALSE(ParseScreen("640x480x3", w, h, depth, err));
	for (const char *text : {"640", "640x", "x480", "640x480x", "4097x1", "1x1x64"})
	{
		CAPTURE(text);
		CHECK_FALSE(ParseScreen(text, w, h, depth, err));
	}
}

TEST_CASE("values: a serial file spec replaces both paths")
{
	std::string tx = "old", rx = "old", err;
	CHECK(ParseSerialFileSpec("rx=a", tx, rx, err));
	CHECK(tx.empty());
	CHECK(rx == "a");
	CHECK(ParseSerialFileSpec("tx=b", tx, rx, err));
	CHECK(tx == "b");
	CHECK(rx.empty());
}

TEST_CASE("values: times")
{
	uint64_t c = 0;
	CHECK(ParseDuration("2K", 8'000'000, c));
	CHECK(c == 2000);
	// no clock rate: no seconds, and nothing divides by it
	CHECK(FormatDuration(1500, 0) == "1500");
	CHECK(FormatDuration(UINT64_MAX / 1000, 1000) == std::to_string(UINT64_MAX / 1000) + "ms");
	for (const char *unit : {"s", "ms", "t", "M", "k", "K", "c"})
		CHECK(IsDurationUnit(unit));
	CHECK_FALSE(IsDurationUnit("x"));
}

TEST_CASE("values: times as tokens")
{
	uint64_t out = 9;
	size_t used = 9;
	auto parse = [&](const char *line, size_t idx = 0, uint64_t tick = 0) {
		return ParseDurationTokens(Tokenize(line), idx, 1000, out, used, tick);
	};
	CHECK_FALSE(ParseDurationTokens({}, 0, 1000, out, used));
	CHECK(used == 0);
	CHECK(parse("none"));
	CHECK(out == 0);
	CHECK(used == 1);
	CHECK(parse("3 t", 0, 10));
	CHECK(out == 30);
	CHECK(used == 2);
	CHECK_FALSE(parse("3 t"));
	CHECK_FALSE(parse("18446744073709551615 t", 0, 10));
	CHECK(parse("5 apples"));
	CHECK(out == 5);
	CHECK(used == 1);
	CHECK(parse("wait 5", 1));
	CHECK(used == 1);
	CHECK_FALSE(parse("wait 5x", 1));
	CHECK_FALSE(parse("5x"));
	CHECK(parse("5+1")); // what is stuck on but is no word starts something else
	CHECK(out == 5);
	CHECK(used == 1);
}

TEST_CASE("values: a setting that is a number is shown as that number")
{
	SettingsInit();
	std::string text;
	CHECK(SettingFormat("default-timeout", text));
	CHECK(text == "60s of guest time");
	CHECK(SettingSetUInt64("default-timeout", 5));
	CHECK(SettingFormat("default-timeout", text));
	CHECK(text == "5");
	SettingsInit();
}

TEST_CASE("values: host forwards and addresses")
{
	HostFwdSpec f;
	CHECK(parseHostFwd(head("tcp::80-10.0.2.15:234", 20), f));
	CHECK(f.guestPort == 23);
	CHECK(parseHostFwd("tcp::65535-10.0.2.255:65535", f));
	CHECK(f.hostPort == 65535);
	for (const char *bad : {"sctp:1-10.0.2.15:2", "tcp::65536-10.0.2.15:2", "tcp::1-10.0.2.15.:2",
							"tcp::1-10.0.2.256:2", "tcp::1-10.0.2.0015:2", "tcp::1-10..2.15:2"})
	{
		CAPTURE(bad);
		CHECK_FALSE(parseHostFwd(bad, f));
	}
}

TEST_CASE("values: ethernet latency")
{
	uint64_t units = 0;
	std::string err;
	CHECK(parseEthLatency("9ms", 1'000'000, units, err));
	CHECK(units == 9000);
	CHECK(parseEthLatency("1000000us", 1'000'000, units, err));
	CHECK(units == 1'000'000);
	CHECK_FALSE(parseEthLatency("10000000us", 1'000'000, units, err));
	CHECK(err.find("expected a duration") != std::string::npos);
	CHECK_FALSE(parseEthLatency(head("201", 2), 1'000'000, units, err));
	CHECK(err.find("needs a unit") != std::string::npos);
	CHECK_FALSE(parseEthLatency("2s", 1'000'000, units, err));
	CHECK(err.find("at most 1s") != std::string::npos);
}

TEST_CASE("values: --eth specs say what is wrong")
{
	EthSpec spec;
	std::string err;
	auto why = [&](const char *text) {
		err.clear();
		if (parseEthSpec(text, spec, err)) checkEthSpec(spec, err);
		return err;
	};
	auto says = [&](const char *text, const char *part) {
		CAPTURE(text);
		CHECK(why(text).find(part) != std::string::npos);
	};
	says("", "empty --eth spec");
	says(",a=b", "needs a kind");
	says("slirp,", "bad --eth option");
	says("slirp:x", "takes no address");
	says("slirp,key=f", "(known: hostfwd)");
	says("hub:h:1,mtu=9", "(known: key)");
	says("hub:h:1,hostfwd=tcp::1-10.0.2.15:2", "host forwards need slirp");
	says("none,key=f", "(none takes none)");
	CHECK(why("slirp,hostfwd=tcp::1-10.0.2.15:2,hostfwd=tcp::3-10.0.2.15:4").empty());
	CHECK(spec.hostfwds.size() == 2);
	CHECK(why("hub:h:1,key=f").empty());
}

TEST_CASE("values: a hub address is HOST[:PORT], the hub tool's own by default")
{
	std::string err, host;
	uint16_t port = 0;
	REQUIRE(parseHubAddress("", host, port, err));
	CHECK(host == "127.0.0.1");
	CHECK(port == 5555);
	REQUIRE(parseHubAddress("example.org", host, port, err));
	CHECK(host == "example.org");
	CHECK(port == 5555);
	REQUIRE(parseHubAddress("h:65535", host, port, err));
	CHECK(host == "h");
	CHECK(port == 65535);
	for (const char *bad : {"host:", ":1", "h:0", "h:65536", "h:9x", "a:b:1"})
	{
		CAPTURE(bad);
		err.clear();
		CHECK_FALSE(parseHubAddress(bad, host, port, err));
		CHECK(err.find(bad) != std::string::npos);
		EthSpec spec; // and it is refused with the command line, not at start-up
		REQUIRE(parseEthSpec(std::string("hub:") + bad, spec, err));
		CHECK_FALSE(checkEthSpec(spec, err));
	}
}

TEST_CASE("values: the shared SHA-256 takes its input in any pieces")
{
	std::array<uint8_t, 150> in;
	for (size_t i = 0; i < in.size(); ++i)
		in[i] = static_cast<uint8_t>(i);
	uint8_t whole[32], pieces[32];
	Sha256 s;
	sha256_init(&s);
	sha256_update(&s, in.data(), in.size());
	sha256_final(&s, whole);
	CHECK(whole[0] == 0xf2); // Python's hashlib: f22b2e61...
	CHECK(whole[1] == 0x2b);
	sha256_init(&s);
	sha256_update(&s, in.data(), 10);
	sha256_update(&s, in.data() + 10, 60);
	sha256_update(&s, in.data() + 70, 80);
	sha256_final(&s, pieces);
	CHECK(std::memcmp(whole, pieces, 32) == 0);
}

#if HAVE_ETH_HUB
TEST_CASE("values: a key of one block is used as it is; wiping wipes")
{
	std::vector<uint8_t> key(64, 'k');
	const std::vector<uint8_t> msg = {'a', 'b', 'c'};
	const auto mac = hmacSha256(key, msg); // Python's hmac: ae0c0e4a...
	CHECK(mac[0] == 0xae);
	CHECK(mac[1] == 0x0c);
	secureZero(key.data(), key.size());
	CHECK(key == std::vector<uint8_t>(64, 0));
}
#endif

#if HAVE_ETH_HUB
TEST_CASE("values: the hub key loader, at its limits")
{
	char path[] = "/tmp/maxivmac_hubkey_XXXXXX";
	const int made = mkstemp(path);
	REQUIRE(made >= 0);
	close(made);
	auto write = [&](const std::string &content, mode_t mode = 0600) {
		FILE *f = std::fopen(path, "wb");
		REQUIRE(f != nullptr);
		std::fwrite(content.data(), 1, content.size(), f);
		std::fclose(f);
		chmod(path, mode);
	};
	// The descriptor the next open() would get: unchanged if nothing was left open.
	auto nextFd = [] {
		const int fd = dup(0);
		close(fd);
		return fd;
	};
	std::vector<uint8_t> key;
	std::string err;
	auto load = [&](const std::string &p) {
		const int before = nextFd();
		const bool ok = loadHubKey(p, key, err);
		CHECK(nextFd() == before);
		return ok;
	};
	write(std::string("0123456789abcdef"));
	CHECK(load(path));
	CHECK(key.size() == kHubKeyMin);
	write("");
	CHECK_FALSE(load(path));
	CHECK(err.find("shorter than 16 bytes") != std::string::npos);
	write(std::string("0123456789abcdef"), 0640);
	CHECK_FALSE(load(path));
	write(std::string(2000, 'x'));
	CHECK_FALSE(load(path));
	CHECK_FALSE(load("/")); // not a regular file
	unlink(path);
}

TEST_CASE("values: a key of one byte repeated is warned about, and only that")
{
	char path[] = "/tmp/maxivmac_hubkey_XXXXXX";
	const int made = mkstemp(path);
	REQUIRE(made >= 0);
	auto warned = [&](const std::string &content) {
		REQUIRE(ftruncate(made, 0) == 0);
		REQUIRE(pwrite(made, content.data(), content.size(), 0) == ssize_t(content.size()));
		char log[] = "/tmp/maxivmac_stderr_XXXXXX";
		const int out = mkstemp(log);
		const int old = dup(2);
		dup2(out, 2);
		std::vector<uint8_t> key;
		std::string err;
		CHECK(loadHubKey(path, key, err));
		std::fflush(stderr);
		dup2(old, 2);
		close(old);
		const bool said = lseek(out, 0, SEEK_END) > 0;
		close(out);
		unlink(log);
		return said;
	};
	CHECK(warned(std::string(20, 'a')));
	CHECK_FALSE(warned("0123456789abcdef"));
	close(made);
	unlink(path);
}
#endif
