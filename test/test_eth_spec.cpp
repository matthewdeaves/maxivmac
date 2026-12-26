// Tests for --eth / --eth-mac / --net-redir parsing and the backend factory.
#include <doctest/doctest.h>

#include "core/option_parse.h"
#include "devices/eth_factory.h"
#include "devices/eth_spec.h"

TEST_CASE("eth spec: hostfwd tcp and udp with and without a guest address")
{
	HostFwdSpec f;
	REQUIRE(parseHostFwd("tcp::8080-10.0.2.15:80", f));
	CHECK_FALSE(f.udp);
	CHECK(f.hostPort == 8080);
	CHECK(f.guestIp == "10.0.2.15");
	CHECK(f.guestPort == 80);
	REQUIRE(parseHostFwd("udp::5000-:5001", f));
	CHECK(f.udp);
	CHECK(f.guestIp.empty());
	CHECK(f.guestPort == 5001);
}

TEST_CASE("eth spec: hostfwd carries an optional host address, default loopback")
{
	HostFwdSpec f;
	REQUIRE(parseHostFwd("tcp::8080-:80", f));
	CHECK(f.hostIp.empty()); // empty means 127.0.0.1 when applied
	REQUIRE(parseHostFwd("tcp:127.0.0.1:8080-10.0.2.15:80", f));
	CHECK(f.hostIp == "127.0.0.1");
	REQUIRE(parseHostFwd("udp:0.0.0.0:5000-:5001", f));
	CHECK(f.hostIp == "0.0.0.0");
	CHECK(f.hostPort == 5000);
	CHECK_FALSE(parseHostFwd("tcp:localhost:8080-:80", f)); // dotted quad only
	CHECK_FALSE(parseHostFwd("tcp:1.2.3:8080-:80", f));
	REQUIRE(parseNetRedir("tcp:8080:10.0.2.15:80", f));
	CHECK(f.hostIp.empty()); // the legacy form is loopback only
}

TEST_CASE("eth spec: malformed hostfwd is rejected")
{
	HostFwdSpec f;
	for (const char *bad : {"", "tcp", "tcp:8080-10.0.2.15:80", "tcp::8080:10.0.2.15:80",
							"tcp::x-10.0.2.15:80", "tcp::70000-10.0.2.15:80", "tcp::8080-10.0.2:80",
							"tcp::8080-10.0.2.15:", "sctp::1-:2", "tcp::8080-10.0.2.256:80"})
		CHECK_MESSAGE(!parseHostFwd(bad, f), bad);
}

TEST_CASE("eth spec: the legacy --slip-redir form still parses")
{
	HostFwdSpec f;
	REQUIRE(parseNetRedir("tcp:8080:10.0.2.15:80", f));
	CHECK(f.hostPort == 8080);
	CHECK(f.guestIp == "10.0.2.15");
	CHECK(f.guestPort == 80);
	REQUIRE(parseNetRedir("udp:53:10.0.2.15:53", f));
	CHECK(f.udp);
	CHECK_FALSE(parseNetRedir("tcp:8080:10.0.2.15", f));
	CHECK_FALSE(parseNetRedir("8080:10.0.2.15:80", f));
}

TEST_CASE("eth spec: --net-redir takes an optional host IP")
{
	HostFwdSpec f;
	REQUIRE(parseNetRedir("tcp:0.0.0.0:8080:10.0.2.15:80", f));
	CHECK(f.hostIp == "0.0.0.0");
	CHECK(f.hostPort == 8080);
	CHECK(f.guestIp == "10.0.2.15");
	CHECK(f.guestPort == 80);
	REQUIRE(parseNetRedir("udp:192.168.1.5:53:10.0.2.15:53", f));
	CHECK(f.udp);
	CHECK(f.hostIp == "192.168.1.5");
	REQUIRE(parseNetRedir("tcp:8080:10.0.2.15:80", f));
	CHECK(f.hostIp.empty());
	CHECK_FALSE(parseNetRedir("tcp::8080:10.0.2.15:80", f));	   // empty host IP
	CHECK_FALSE(parseNetRedir("tcp:host:8080:10.0.2.15:80", f));  // not a dotted quad
	CHECK_FALSE(parseNetRedir("tcp:1.2.3.4:8080:10.0.2.15:80:1", f));
}

TEST_CASE("eth spec: --slip-redir keeps upstream's all-interfaces binding")
{
	CHECK(legacyRedirAllInterfaces("tcp:8080:10.0.2.15:80") == "tcp:0.0.0.0:8080:10.0.2.15:80");
	CHECK(legacyRedirAllInterfaces("udp:53:10.0.2.15:53") == "udp:0.0.0.0:53:10.0.2.15:53");
	CHECK(legacyRedirAllInterfaces("tcp:127.0.0.1:8080:10.0.2.15:80") ==
		  "tcp:127.0.0.1:8080:10.0.2.15:80");
	CHECK(legacyRedirAllInterfaces("garbage") == "garbage");
	HostFwdSpec f;
	REQUIRE(parseNetRedir(legacyRedirAllInterfaces("tcp:8080:10.0.2.15:80"), f));
	CHECK(f.hostIp == "0.0.0.0");
}

TEST_CASE("eth spec: MAC parsing")
{
	std::array<uint8_t, 6> m{};
	REQUIRE(parseMac("02:00:00:aa:BB:cc", m));
	CHECK(m == std::array<uint8_t, 6>{2, 0, 0, 0xAA, 0xBB, 0xCC});
	CHECK(parseMac("02-00-00-aa-bb-cc", m));
	CHECK_FALSE(parseMac("01:00:5e:00:00:01", m)); // multicast
	CHECK_FALSE(parseMac("02:00:00:aa:bb", m));
	CHECK_FALSE(parseMac("02:00:00:aa:bb:gg", m));
	CHECK_FALSE(parseMac("02:00:00:aa:bb:cc:dd", m));
	CHECK_FALSE(parseMac("", m));
}

TEST_CASE("eth spec: kind, argument and options")
{
	EthSpec s;
	std::string err;
	REQUIRE(parseEthSpec("slirp", s, err));
	CHECK(s.kind == "slirp");
	CHECK(s.arg.empty());
	REQUIRE(parseEthSpec("slirp,hostfwd=tcp::8080-:80,hostfwd=udp::53-10.0.2.15:53", s, err));
	CHECK(s.hostfwds.size() == 2);
	CHECK(s.options.size() == 2);
	REQUIRE(parseEthSpec("hub:example.org:9000,foo=bar", s, err)); // a future kind parses already
	CHECK(s.kind == "hub");
	CHECK(s.arg == "example.org:9000");
	CHECK(s.options.size() == 1);
	CHECK(checkEthSpec(s = {}, err) == false); // no kind at all
	REQUIRE(parseEthSpec("hub:example.org:9000", s, err));
	CHECK(checkEthSpec(s, err)); // only a hub takes an address, and it may
	REQUIRE(parseEthSpec("x,a=1,b=2", s, err)); // two different options are not one given twice
	CHECK(s.options.size() == 2);
}

TEST_CASE("eth spec: bad specs report an error")
{
	EthSpec s;
	std::string err;
	CHECK_FALSE(parseEthSpec("", s, err));
	CHECK_FALSE(parseEthSpec(",hostfwd=x", s, err));
	CHECK_FALSE(parseEthSpec("slirp,hostfwd", s, err));
	CHECK_FALSE(parseEthSpec("slirp,hostfwd=tcp::bad", s, err));
	CHECK(err.find("hostfwd") != std::string::npos);
}

TEST_CASE("eth spec: port 0 is no port, on either end of a forward")
{
	EthSpec s;
	std::string err;
	for (const char *bad : {"slirp,hostfwd=tcp::0-:80", "slirp,hostfwd=tcp::8080-:0",
							"slirp,hostfwd=udp::0-10.0.2.15:53"})
	{
		CAPTURE(bad);
		CHECK_FALSE(parseEthSpec(bad, s, err));
	}
}

TEST_CASE("eth spec: nothing is silently dropped")
{
	EthSpec s;
	std::string err;
	CHECK_FALSE(parseEthSpec("hub,key=", s, err));
	CHECK_FALSE(parseEthSpec("hub,key=a,key=b", s, err));
	CHECK(err.find("'key' is given twice") != std::string::npos);
	REQUIRE(parseEthSpec("hub,hostfwd=tcp::8080-:80", s, err));
	CHECK_FALSE(checkEthSpec(s, err));
	CHECK(err.find("hostfwd") != std::string::npos);
}

TEST_CASE("serial file: spec takes tx= and rx= once each, with a path")
{
	std::string tx, rx, err;
	REQUIRE(ParseSerialFileSpec("tx=a,rx=b", tx, rx, err));
	CHECK(tx == "a");
	CHECK(rx == "b");
	for (const char *bad : {"", "tx=", "rx=a,rx=b", "tz=a", "tx=a,", "tx"})
	{
		CHECK_FALSE(ParseSerialFileSpec(bad, tx, rx, err));
		CHECK(err.find("file:") != std::string::npos);
	}
}

TEST_CASE("eth factory: none gives a link-down backend; unknown kinds fall back to none")
{
	auto n = CreateEthBackend("none", {});
	REQUIRE(n);
	CHECK_FALSE(n->linkUp());
	CHECK_FALSE(n->send(std::vector<uint8_t>(60, 0)));
	CHECK(n->peekSize() == 0);
	auto u = CreateEthBackend("carrier-pigeon", {});
	REQUIRE(u);
	CHECK_FALSE(u->linkUp());
	auto bad = CreateEthBackend("slirp,hostfwd=nonsense", {});
	REQUIRE(bad);
	CHECK_FALSE(bad->linkUp());
}

#include "core/config_loader.h"

namespace
{
LaunchConfig parseArgs(std::vector<const char *> args)
{
	args.insert(args.begin(), "maxivmac");
	return ParseCommandLine(int(args.size()), const_cast<char **>(args.data()));
}
} // namespace

TEST_CASE("eth spec: hub:HOST:PORT splits into kind hub and arg HOST:PORT")
{
	EthSpec s;
	std::string err;
	REQUIRE(parseEthSpec("hub:127.0.0.1:5555", s, err));
	CHECK(s.kind == "hub");
	CHECK(s.arg == "127.0.0.1:5555");
	REQUIRE(parseEthSpec("hub:example.org:5555", s, err));
	CHECK(s.arg == "example.org:5555");
}

TEST_CASE("cli: --scsiN, --eth and --eth-mac")
{
#if HAVE_SLIRP
	const char *eth = "slirp,hostfwd=tcp::8080-:80";
#else
	const char *eth = "none"; // a build refuses the adapters it has not got
#endif
	const std::string ethArg = std::string("--eth=") + eth;
	LaunchConfig lc = parseArgs(
		{"--scsi4=daynaport", "--scsi0=none", ethArg.c_str(), "--eth-mac=02:00:00:aa:bb:cc"});
	CHECK(lc.scsiTargets[4] == "daynaport");
	CHECK(lc.scsiTargets[0] == "none");
	CHECK(lc.scsiTargets[6].empty());
	CHECK(lc.eth == eth);
	CHECK(lc.ethMac == "02:00:00:aa:bb:cc");
	CHECK(lc.ethLatency.empty());
	CHECK(lc.diskPaths.empty()); // none of them was mistaken for a disk image
}

TEST_CASE("cli: --report-odd-access is off unless asked for")
{
	CHECK_FALSE(parseArgs({}).reportOddAccess);
	CHECK(parseArgs({"--report-odd-access"}).reportOddAccess);
}

TEST_CASE("cli: --eth-latency")
{
	CHECK(parseArgs({"--eth-latency=5ms"}).ethLatency == "5ms");
	CHECK(parseArgs({"--eth-latency=0"}).ethLatency == "0");
}

#if HAVE_SLIRP // without it a forward is refused: see test_launch_options.cpp
TEST_CASE("cli: --net-redir and its former name --slip-redir feed the same list")
{
	LaunchConfig lc =
		parseArgs({"--net-redir=tcp:8080:10.0.2.15:80", "--slip-redir=udp:53:10.0.2.15:53"});
	REQUIRE(lc.netRedirs.size() == 2);
	CHECK(lc.netRedirs[0] == "tcp:8080:10.0.2.15:80");		   // loopback only
	CHECK(lc.netRedirs[1] ==
		  "udp:0.0.0.0:53:10.0.2.15:53"); // --slip-redir: upstream's all interfaces
}
#endif

TEST_CASE("config: --speed accepts upstream's 255 and max")
{
	CHECK(parseArgs({"--speed=255"}).speed == 255);
	CHECK(parseArgs({"--speed", "255"}).speed == 255);
	CHECK(parseArgs({"--speed=max"}).speed == 255);
}

/* A value these cannot read ends the program with status 2, so the refusals are
   in test/run_script_tests.sh. */
TEST_CASE("config: --speed and --scale take whole numbers in range")
{
	CHECK(parseArgs({"--speed=3"}).speed == 3);
	CHECK(parseArgs({"--speed", "5"}).speed == 5);
	CHECK(parseArgs({"--speed", "4x"}).speed == 2);
	CHECK(parseArgs({"--scale=4"}).scale == 4);
	CHECK(parseArgs({"--scale", "8"}).scale == 8);
}

TEST_CASE("config: the command line is merged over a .mac file, and wins")
{
	LaunchConfig file;
	file.speed = 2;
	file.ramMB = 4;
	file.eth = "none";
	file.diskPaths = {"a.hfs"};
	LaunchConfig cmd = parseArgs({"--speed=0", "--report-odd-access", "b.hfs"});
	LaunchConfig m = MergeLaunchConfig(cmd, file);
	CHECK(m.speed == 0);
	CHECK(m.ramMB == 4);
	CHECK(m.eth == "none");
	CHECK(m.reportOddAccess);
	CHECK(m.diskPaths == std::vector<std::string>{"a.hfs", "b.hfs"});
}

TEST_CASE("config: a .mac file and the command line pass one validator")
{
	LaunchConfig lc;
	lc.model = MacModel::SE;
	CHECK(CheckLaunchConfig(lc).empty());
	void (*const spoils[])(LaunchConfig &) = {[](LaunchConfig &c) { c.scsiTargets[4] = "bogus"; },
		[](LaunchConfig &c) { c.ethMac = "zz"; },
		[](LaunchConfig &c) { c.ethLatency = "bogus"; },
		[](LaunchConfig &c) { c.netRedirs = {"bogus"}; },
		[](LaunchConfig &c) { c.eth = "carrier-pigeon"; },
		[](LaunchConfig &c) { c.eth = "hub"; }};
	for (auto *spoil : spoils)
	{
		LaunchConfig bad = lc;
		spoil(bad);
		CHECK_FALSE(CheckLaunchConfig(bad).empty());
	}
}

TEST_CASE("eth spec: an address is read from its own characters only")
{
	std::array<uint8_t, 6> mac{};
	const std::string_view longer = "02:00:00:00:00:012";
	REQUIRE(parseMac(longer.substr(0, 17), mac));
	CHECK(mac[5] == 1);
}
