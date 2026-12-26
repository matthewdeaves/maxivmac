// The option table and its checks (config_loader.cpp): what each option sets,
// what is refused and with what words, and what a .mac file cannot override.
#include <doctest/doctest.h>

#include "core/config_loader.h"
#include "core/exit_status.h"

#include <cstdio>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>

namespace
{
using Args = std::vector<std::string>;

LaunchConfig parse(const Args &args)
{
	std::vector<char *> argv{const_cast<char *>("maxivmac")};
	for (const auto &a : args)
		argv.push_back(const_cast<char *>(a.c_str()));
	return ParseCommandLine(static_cast<int>(argv.size()), argv.data());
}

struct Outcome
{
	int status = -1;
	std::string err; // what was written to stderr
};

// Run in a child process: a refused command line ends the program.
template <typename F> Outcome inChild(F f)
{
	Outcome o;
	int fd[2];
	REQUIRE(pipe(fd) == 0);
	std::fflush(nullptr);
	const pid_t pid = fork();
	REQUIRE(pid >= 0);
	if (pid == 0)
	{
		dup2(fd[1], 2);
		close(fd[0]);
		f();
		std::fflush(nullptr);
		_exit(0);
	}
	close(fd[1]);
	char buf[4096];
	ssize_t n;
	while ((n = read(fd[0], buf, sizeof buf)) > 0)
		o.err.append(buf, static_cast<size_t>(n));
	close(fd[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	if (WIFEXITED(st)) o.status = WEXITSTATUS(st);
	return o;
}

bool has(const std::string &text, const std::string &part)
{
	return text.find(part) != std::string::npos;
}
} // namespace

TEST_CASE("options: each row sets its own field")
{
	CHECK(parse({"--record=g"}).headless);
	CHECK(parse({"--record=g"}).recordPath == "g");
	CHECK(parse({"--verify=g"}).headless);
	CHECK_FALSE(parse({"--trace=t"}).headless);
	const LaunchConfig dbg = parse({"--debugger"});
	CHECK(dbg.debugger);
	CHECK(dbg.explicitDebugger);
	CHECK(parse({"--debugserver"}).debugServerPath == "auto");
	CHECK(parse({"--debugserver=/s"}).debugServerPath == "/s");
	const LaunchConfig script = parse({"--dbg-script", "a", "--dbg-script=b"});
	CHECK(script.dbgScripts == Args{"a", "b"});
	CHECK(script.debugger);
	CHECK_FALSE(script.explicitDebugger);
	CHECK_FALSE(parse({"--dbg-script=a", "--debugserver"}).debugger);
	CHECK(parse({"-h"}).help);
	CHECK(parse({"--help"}).help);
#if HAVE_SLIRP // a build without it refuses a forward
	CHECK(parse({"--slip-redir=tcp:1:10.0.2.15:2"}).netRedirs == Args{"tcp:0.0.0.0:1:10.0.2.15:2"});
#endif
	const LaunchConfig files = parse({"a.img", "x.mac", "b"});
	CHECK(files.macFilePath == "x.mac");
	CHECK(files.diskPaths == Args{"a.img", "b"});
	CHECK(parse({".mac"}).macFilePath == ".mac");
	CHECK(parse({"mac"}).diskPaths == Args{"mac"});
}

TEST_CASE("options: what the command line named")
{
	CHECK_FALSE(parse({}).romOnCommandLine);
	CHECK(parse({"--rom=r"}).romOnCommandLine);
	CHECK_FALSE(parse({}).deviceOnCommandLine);
	const std::vector<Args> devices = {{"--eth=none"},
#if HAVE_SLIRP
									   {"--net-redir=tcp:1:10.0.2.15:2", "x.mac"},
#endif
									   {"--serial-a=loopback"},
									   {"--serial-b=loopback"},
									   {"--scsi3=none"}};
	for (const auto &args : devices)
	{
		CAPTURE(args[0]);
		CHECK(parse(args).deviceOnCommandLine);
	}
}

TEST_CASE("options: a refused command line says why and exits 2")
{
	struct Case
	{
		Args args;
		const char *says;
	};
	const std::vector<Case> cases = {
		{{"--nope"}, "unknown option '--nope'"},
		{{"--headless=1"}, "--headless takes no value"},
		{{"--rom="}, "--rom needs a value"},
		{{"--rom"}, "--rom needs a value"},
		{{"--rom", "--headless"}, "--rom needs a value"},
		{{"--dbg-script"}, "--dbg-script needs a value"},
		{{"--rom=a", "--rom=b"}, "--rom is given twice"},
		{{"--debugserver", "--debugserver"}, "--debugserver is given twice"},
		{{"--scale=0"}, "--scale: need a number from 1 to 16, not '0'"},
		{{"--ram=3x"}, "--ram: bad RAM size"},
		{{""}, "an empty argument is not a disk image"},
		{{"a.mac", "b.mac"}, "only one .mac file"},
		{{"--debugger", "--debugserver"}, "mutually exclusive"},
		{{"--record=a", "--verify=b"}, "--record and --verify cannot be used together"},
		{{"--verify=a", "--speed=0"}, "--speed cannot be used with --verify"},
		{{"--log-start=5"}, "--log-start needs --log-count"},
		{{"--snapshot-interval=5"}, "need --record, --verify or --trace"},
		{{"--max-instructions=5"}, "need --record, --verify or --trace"},
		{{"x.mac", "--model=MacSE"}, "--model cannot be used with a .mac file"},
		{{"x.mac", "--model=bogus"}, "unknown model"},
		{{"--model=bogus", "--headless"}, "unknown model 'bogus'"},
		{{"x.mac", "--romdir=d"}, "--romdir cannot be used with a .mac file"},
		{{"--eth=carrier-pigeon"}, "--eth=carrier-pigeon"},
		{{"--eth=hub:h:0"}, "bad hub port"},
		{{"--diag=scsi,bogus"}, "unknown diag subsystem 'bogus' (all, or extfs,clip,"},
		{{"--eth-mac=zz"}, "bad --eth-mac 'zz'"},
		{{"--eth-latency=soon"}, "soon"},
		{{"--net-redir=nonsense"}, "bad --net-redir 'nonsense'"},
		{{"--serial-a=modem"}, "unknown serial mode 'modem'"},
		{{"--serial-b=file:"}, "tx="},
		{{"--scsi0=disk"}, "--scsi0: "},
		{{"--scsi2=disk"}, "--scsi2: "},
		{{"--model=MacSE", "--scsi4=daynaport", "--eth-mac=zz"}, "bad --eth-mac 'zz'"},
		{{"--model=MacPlus", "--ram=8M"},
		 "--ram=8M: the MacPlus does not have that size (1M, 2M, 4M)"},
		{{"--model=Mac128K", "--ram=1M"}, "(fixed; --ram cannot change it)"},
		{{"--model=MacII", "--report-odd-access"}, "has a 68020"},
#if HAVE_SLIRP
		{{"--model=MacPlus", "--eth=slirp"}, "need a network adapter"},
#else
		{{"--eth=slirp"}, "--eth=slirp is not in this build"},
#endif
	};
	for (const auto &c : cases)
	{
		CAPTURE(c.says);
		const Outcome o = inChild([&] { parse(c.args); });
		CHECK(o.status == kExitBadUsage);
		CHECK(has(o.err, c.says));
	}
}

TEST_CASE("options: combinations that are not refused")
{
	const std::vector<Args> fine = {
		{"--log-start=5", "--log-count=2"},
		{"--log-count=2"},
		{"--snapshot-interval=5", "--record=g"},
		{"--max-instructions=5", "--verify=g"},
		{"--snapshot-interval=5", "--trace=t"},
		{"--max-instructions=5", "--trace-cpu=t"},
		{"--verify=g"},
		{"--speed=0", "--record=g"},
		{"--serial-a=pty", "--serial-b=file:tx=a"},
		{"--serial-a=loopback"},
		{"x.mac", "--rom=r"},
#if HAVE_SLIRP
		{"x.mac", "--eth=slirp"}, // the file may bring the adapter
		{"--eth=slirp"},		  // and so may a model chosen later
#endif
		{"--model=MacII"},
		{"--model=MacSE", "--ram=4M"},
		{"--model=MacPlus", "--report-odd-access"},
		{"--report-odd-access"},
		{"--eth=none", "--eth-mac=02:00:00:00:00:01", "--eth-latency=1ms"},
	};
	for (const auto &args : fine)
	{
		CAPTURE(args[0]);
		const Outcome o = inChild([&] { parse(args); });
		CHECK(o.status == 0);
		CHECK(o.err.empty());
	}
	const Outcome o = inChild([] { parse({"--model=bogus"}); }); // at the keyboard too
	CHECK(o.status == 2);
	CHECK(has(o.err, "unknown model 'bogus' (Twig43, Twiggy, Mac128K,"));
}

#if HAVE_SLIRP
TEST_CASE("options: network options need what they act through")
{
	LaunchConfig lc;
	lc.model = MacModel::SE;
	lc.ethMac = "zz"; // a bad value is not lost behind the later checks
	CHECK(has(CheckLaunchConfig(lc), "bad --eth-mac"));
	lc.ethMac.clear();
	lc.eth = "none"; // asks for nothing
	CHECK(CheckLaunchConfig(lc).empty());
	lc.eth.clear();
	lc.ethMac = "02:00:00:00:00:01";
	CHECK(has(CheckLaunchConfig(lc), "need a network adapter"));
	lc.ethMac.clear();
	lc.ethLatency = "1ms";
	CHECK(has(CheckLaunchConfig(lc), "need a network adapter"));
	lc.ethLatency.clear();
	lc.eth = "slirp";
	CHECK(has(CheckLaunchConfig(lc), "need a network adapter"));
	lc.scsiTargets[4] = "daynaport";
	CHECK(CheckLaunchConfig(lc).empty());

	lc.netRedirs = {"tcp:1:10.0.2.15:2"};
	CHECK(CheckLaunchConfig(lc).empty()); // adapter with slirp
	lc.eth.clear();
	CHECK(CheckLaunchConfig(lc).empty()); // at the keyboard slirp is the default
	lc.headless = true;
	CHECK(has(CheckLaunchConfig(lc), "--net-redir needs"));
	lc.eth = "slirp";
	CHECK(CheckLaunchConfig(lc).empty());
	lc.eth = "none";
	CHECK(has(CheckLaunchConfig(lc), "--net-redir needs"));
	lc.scsiTargets[4].clear();
	lc.eth = "slirp";
	CHECK(has(CheckLaunchConfig(lc), "need a network adapter"));
	lc.eth.clear();
	CHECK(has(CheckLaunchConfig(lc), "--net-redir needs"));
	LaunchConfig typed = parse({"--serial-a=slip", "--net-redir=tcp:1:10.0.2.15:2"});
	CHECK(CheckLaunchConfig(typed).empty());
	lc.serialB = "slip"; // a serial line carries the forwards too
	CHECK(CheckLaunchConfig(lc).empty());
}
#else
TEST_CASE("options: a build without SLIRP refuses the serial line that needs it")
{
	const Outcome o = inChild([] { parse({"--serial-a=slip"}); });
	CHECK(has(o.err, "no SLIP"));
}
#endif

TEST_CASE("options: --help lists the sizes and the diagnostic names")
{
	const std::string help = inChild([] { PrintUsage("maxivmac"); }).err;
	CHECK(has(help, "MacPlus: 1M, 2M, 4M\n"));
	CHECK(has(help, "MacII: 2M, 8M, 32M, 128M\n"));
	CHECK(has(help, "Mac128K: fixed; --ram cannot change it\n"));
	CHECK(help.find("MacPlus: 1M") == help.rfind("MacPlus: 1M"));		// under --ram only
	CHECK(help.find("extfs,clip,ser,") == help.rfind("extfs,clip,ser,")); // under --diag only
	CHECK(has(help, "\n                     extfs,clip,ser,"));
	// every text starts in the same column, a long name one blank after it
	CHECK(has(help, "\n  --rom=PATH       Path to ROM file"));
	CHECK(has(help, "\n  --report-odd-access Report word"));
	// each option that has a default or a list of values shows it
	for (const char *part :
		 {"(default: 10ms)", "(default: 10000)", "(default: 30000000)", "MacPlus, MacSE",
		  "loopback, file:tx=PATH[,rx=PATH], pty, slip", "hub[:HOST[:PORT]][,key=FILE]"})
	{
		CAPTURE(part);
		CHECK(has(help, part));
	}
	CHECK(has(help, "(default: " + std::to_string(EmulatorConfig{}.speed) + ")"));
}

TEST_CASE("options: an unknown option is shown with the list of the known ones")
{
	const Outcome o = inChild([] { parse({"--nope"}); });
	CHECK(o.status == kExitBadUsage);
	CHECK(has(o.err, "Error: unknown option '--nope'\n\nUsage: maxivmac"));
}

#if !HAVE_SLIRP
TEST_CASE("options: a build without SLIRP refuses a port forward, at the keyboard too")
{
	const std::vector<Args> forwards = {
		{"--scsi4=daynaport", "--net-redir=tcp:8080:10.0.2.15:80"},
		{"--net-redir=tcp:8080:10.0.2.15:80", "x.mac"},
		{"--serial-a=pty", "--scsi4=daynaport", "--slip-redir=tcp:1:10.0.2.15:2"}};
	for (const auto &args : forwards)
	{
		CAPTURE(args[0]);
		const Outcome o = inChild([&] { parse(args); });
		CHECK(o.status == kExitBadUsage);
		CHECK(has(o.err, "a port forward needs libslirp"));
	}
	LaunchConfig lc; // and from a .mac file
	lc.scsiTargets[4] = "daynaport";
	lc.netRedirs = {"tcp:1:10.0.2.15:2"};
	CHECK(has(CheckLaunchConfig(lc), "a port forward needs libslirp"));
	const std::string help = inChild([] { PrintUsage("maxivmac"); }).err;
	CHECK(has(help, "this build has no libslirp"));
	CHECK(has(help, "slirp[,hostfwd=FWD...]  (not in this build)"));
}
#endif

TEST_CASE("options: forwards and adapter settings need what they act through")
{
#if HAVE_SLIRP
	CHECK(parse({"--slip-redir=tcp:1:10.0.2.15:2", "--serial-a=pty", "--scsi4=daynaport"})
			  .netRedirs.size() == 1); // the upstream spelling
	LaunchConfig lc;
	lc.netRedirs = {"tcp:1:10.0.2.15:2"};
	CHECK(has(CheckLaunchConfig(lc), "--net-redir needs"));
	lc.scsiTargets[4] = "daynaport";
	CHECK(CheckLaunchConfig(lc).empty()); // at the keyboard slirp is the default
	lc.headless = true;
	CHECK(has(CheckLaunchConfig(lc), "--net-redir needs"));
	lc.headless = false;
	lc.eth = "none";
	CHECK(has(CheckLaunchConfig(lc), "--net-redir needs"));
#ifndef _WIN32
	lc.eth = "hub";
	CHECK(has(CheckLaunchConfig(lc), "--net-redir needs"));
#endif
#endif

	LaunchConfig bare;
	bare.eth = "none";
	CHECK(CheckLaunchConfig(bare).empty());
	bare.ethMac = "02:00:00:00:00:01";
	CHECK(has(CheckLaunchConfig(bare), "need a network adapter"));
	bare.ethMac.clear();
	bare.ethLatency = "1ms";
	CHECK(has(CheckLaunchConfig(bare), "need a network adapter"));

	// a bad value is what gets reported, not what would follow from it
	LaunchConfig bad;
	bad.scsiTargets[4] = "daynaport";
	bad.eth = "bogus";
	CHECK(has(CheckLaunchConfig(bad), "unknown --eth kind 'bogus' (slirp, hub, none)"));
}

TEST_CASE("options: a .mac file cannot override the command line")
{
	LaunchConfig file;
	file.model = MacModel::SE;
	file.modelExplicit = true;
	file.romPath = "f.rom";
	file.serialA = "pty";
	file.serialB = "pty";
	file.eth = "slirp";
	file.ethMac = "02:00:00:00:00:01";
	file.ethLatency = "1ms";
	file.scsiTargets[0] = "none";
	file.scsiTargets[6] = "daynaport";
	file.ramMB = 2;
	file.speed = 3;
	file.screenW = 640;
	file.screenH = 480;
	file.screenDepth = 1;
	file.sharedDirs = {"f"};
	file.netRedirs = {"f"};

	const LaunchConfig all = MergeLaunchConfig({}, file);
	CHECK(all.model == MacModel::SE);
	CHECK(all.modelExplicit);
	CHECK(all.romPath == "f.rom");
	CHECK(all.serialA == "pty");
	CHECK(all.serialB == "pty");
	CHECK(all.eth == "slirp");
	CHECK(all.ethMac == file.ethMac);
	CHECK(all.ethLatency == "1ms");
	CHECK(all.scsiTargets == file.scsiTargets);
	CHECK(all.ramMB == 2);
	CHECK(all.speed == 3);
	CHECK(all.screenW == 640);
	CHECK(all.screenH == 480);
	CHECK(all.screenDepth == 1);

	CHECK_FALSE(MergeLaunchConfig(all, {}).modelExplicit); // the file says, not the command line

	LaunchConfig cmd;
	cmd.romPath = "c.rom";
	cmd.serialA = cmd.serialB = "loopback";
	cmd.eth = "none";
	cmd.ethMac = "02:00:00:00:00:02";
	cmd.ethLatency = "2ms";
	cmd.scsiTargets[6] = "none";
	cmd.ramMB = 4;
	cmd.speed = 0;
	cmd.screenW = 800;
	cmd.screenH = 600;
	cmd.screenDepth = 0;
	cmd.sharedDirs = {"c"};
	cmd.netRedirs = {"c"};
	const LaunchConfig won = MergeLaunchConfig(cmd, file);
	CHECK(won.romPath == "c.rom");
	CHECK(won.serialA == "loopback");
	CHECK(won.serialB == "loopback");
	CHECK(won.eth == "none");
	CHECK(won.ethMac == cmd.ethMac);
	CHECK(won.ethLatency == "2ms");
	CHECK(won.scsiTargets[6] == "none");
	CHECK(won.scsiTargets[0] == "none");
	CHECK(won.ramMB == 4);
	CHECK(won.speed == 0);
	CHECK(won.screenW == 800);
	CHECK(won.screenH == 600);
	CHECK(won.screenDepth == 0);
	CHECK(won.sharedDirs == Args{"f", "c"});
	CHECK(won.netRedirs == Args{"f", "c"});
}
#endif // !_WIN32
