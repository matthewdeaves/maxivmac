// ctest "eth_hub_ethhub": starts the real ethhub (its path is the argument) on a
// free loopback port and checks unicast and broadcast delivery between three
// EthHub backends, first on a plain hub, then on one that wants a key (the
// keyed hello).  Exit 0 = all good.
//
// ctest "guest_packet" (eth-hub-it ETHHUB MAXIVMAC ROM SCRIPT): the emulator
// runs test/scripts/guest_packet.dbg on the hub, and a backend here answers
// the frame the guest sends.  A packet goes from the guest to the host and back.
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "devices/eth_hub.h"
#include "devices/eth_hub_auth.h"

namespace
{
using Mac = std::array<uint8_t, 6>;
constexpr Mac kBcast = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

std::vector<uint8_t> frame(const Mac &dst, const Mac &src, uint8_t tag)
{
	std::vector<uint8_t> f(60, tag);
	std::copy(dst.begin(), dst.end(), f.begin());
	std::copy(src.begin(), src.end(), f.begin() + 6);
	f[12] = 0x88;
	f[13] = 0xB5; // local experimental ethertype
	return f;
}

struct Node
{
	const char *name;
	Mac mac;
	std::unique_ptr<EthHub> hub;
};

int failures = 0;
void check(bool ok, const char *what)
{
	printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) failures++;
}

// Poll every node for `ms`; collect the frames each one receives.
std::vector<std::vector<std::vector<uint8_t>>> pump(std::vector<Node> &nodes, int ms)
{
	std::vector<std::vector<std::vector<uint8_t>>> got(nodes.size());
	const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
	while (std::chrono::steady_clock::now() < end)
	{
		for (size_t i = 0; i < nodes.size(); i++)
		{
			nodes[i].hub->poll();
			while (const size_t n = nodes[i].hub->peekSize())
			{
				std::vector<uint8_t> f(n);
				nodes[i].hub->receive(f);
				got[i].push_back(std::move(f));
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	return got;
}

// Three backends on the hub at `addr`.
void exchange(const char *addr, const char *keyFile)
{
	EthHub::Options opt;
	if (keyFile)
	{
		std::string kerr;
		const bool loaded = loadHubKey(keyFile, opt.key, kerr);
		check(loaded, "the key file is read");
		if (!loaded) return;
	}
	std::vector<Node> n;
	const Mac macs[3] = {
		{0x02, 0, 0, 0, 0, 0x0A}, {0x02, 0, 0, 0, 0, 0x0B}, {0x02, 0, 0, 0, 0, 0x0C}};
	const char *names[3] = {"A", "B", "C"};
	for (int i = 0; i < 3; i++)
	{
		std::string err;
		auto h = EthHub::create(addr, err, opt);
		check(h != nullptr, "a backend connects");
		if (!h)
		{
			fprintf(stderr, "%s\n", err.c_str());
			return;
		}
		n.push_back({names[i], macs[i], std::move(h)});
	}
	pump(n, 200); // let the hellos arrive

	// 1. B broadcasts: A and C get it, B (the sender's port) does not.
	{
		const auto f = frame(kBcast, n[1].mac, 1);
		check(n[1].hub->send(f), "B sends a broadcast");
		auto g = pump(n, 400);
		check(g[0].size() == 1 && g[0][0] == f, "broadcast from B reaches A, byte for byte");
		check(g[2].size() == 1 && g[2][0] == f, "broadcast from B reaches C");
		check(g[1].empty(), "broadcast is not echoed back to B");
	}
	// 2. A unicast to B (the hub learned B's MAC from step 1): only B gets it.
	{
		const auto f = frame(n[1].mac, n[0].mac, 2);
		check(n[0].hub->send(f), "A sends a unicast to B");
		auto g = pump(n, 400);
		check(g[1].size() == 1 && g[1][0] == f, "unicast A->B reaches B");
		check(g[0].empty() && g[2].empty(), "unicast A->B reaches nobody else");
	}
	// 3. B unicast to A (A's MAC was learned from step 2).
	{
		const auto f = frame(n[0].mac, n[1].mac, 3);
		check(n[1].hub->send(f), "B sends a unicast to A");
		auto g = pump(n, 400);
		check(g[0].size() == 1 && g[0][0] == f, "unicast B->A reaches A");
		check(g[1].empty() && g[2].empty(), "unicast B->A reaches nobody else");
	}
	// 4. A broadcasts: B and C get it.
	{
		const auto f = frame(kBcast, n[0].mac, 4);
		check(n[0].hub->send(f), "A sends a broadcast");
		auto g = pump(n, 400);
		check(g[1].size() == 1 && g[1][0] == f && g[2].size() == 1 && g[2][0] == f,
			  "broadcast from A reaches B and C");
		check(g[0].empty(), "broadcast is not echoed back to A");
	}
	// 5. unknown unicast floods to the others.
	{
		const Mac nobody = {0x02, 0, 0, 0, 0, 0x77};
		const auto f = frame(nobody, n[2].mac, 5);
		n[2].hub->send(f);
		auto g = pump(n, 400);
		check(g[0].size() == 1 && g[1].size() == 1 && g[2].empty(),
			  "unknown unicast from C floods to A and B");
	}
}

// What the emulator is to be run with, in the order of the command line.
struct Guest
{
	const char *emulator, *rom, *script;
};

// Answers every "ping" of type 88B5 with "pong", to whoever sent it.
void answer(EthHub &hub, int &pings)
{
	hub.poll();
	while (const size_t n = hub.peekSize())
	{
		std::vector<uint8_t> f(n);
		hub.receive(f);
		if (n < 18 || f[12] != 0x88 || f[13] != 0xB5 || std::string(&f[14], &f[18]) != "ping")
			continue;
		pings++;
		const Mac mac = {0x02, 0, 0, 0, 0, 0x0E};
		std::copy_n(f.begin() + 6, 6, f.begin());
		std::copy(mac.begin(), mac.end(), f.begin() + 6);
		f[15] = 'o';
		hub.send(f);
	}
}

// Starts the emulator on the hub at `addr`, its output into `log`.
pid_t startGuest(const Guest &g, const std::string &addr, int log)
{
	const pid_t pid = fork();
	if (pid != 0) return pid;
	dup2(log, STDOUT_FILENO);
	dup2(log, STDERR_FILENO);
	const std::string rom = std::string("--rom=") + g.rom;
	const std::string script = std::string("--dbg-script=") + g.script;
	const std::string eth = "--eth=hub:" + addr;
	alarm(100); // an emulator that hangs must not outlive the test
	execl(g.emulator, g.emulator, "--headless", "--silent", "--model=MacPlus", rom.c_str(),
		  script.c_str(), "--scsi4=daynaport", eth.c_str(), "--eth-mac=02:00:00:aa:bb:cc",
		  static_cast<char *>(nullptr));
	_exit(127);
}

std::string readAll(int fd)
{
	std::string s;
	char buf[4096];
	lseek(fd, 0, SEEK_SET);
	for (ssize_t n; (n = read(fd, buf, sizeof buf)) > 0;)
		s.append(buf, static_cast<size_t>(n));
	return s;
}

void guestExchange(const std::string &addr, const Guest &g)
{
	std::string err;
	auto peer = EthHub::create(addr, err, {});
	check(peer != nullptr, "the answering backend connects");
	char path[] = "/tmp/eth-guest-XXXXXX";
	const int log = mkstemp(path);
	check(log >= 0, "a file for the emulator's output");
	if (!peer || log < 0) return;
	unlink(path);
	const pid_t pid = startGuest(g, addr, log);
	int pings = 0, status = -1;
	while (pid > 0 && waitpid(pid, &status, WNOHANG) == 0)
	{
		answer(*peer, pings);
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	const std::string out = readAll(log);
	close(log);
	check(pings == 1, "the guest's frame arrives, once");
	check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the guest's script ends with 0");
	// the record's length (60 bytes of frame and 4 of checksum), then the answer
	check(out.find("100300: 00 40") != std::string::npos &&
			  out.find("100314: 70 6F 6E 67") != std::string::npos,
		  "the answer is in the guest's memory");
	if (failures) printf("%s\n", out.c_str());
}

// Starts the hub, hands `use` the address it says it listens on, stops it.
void onHub(const char *hubBin, const char *keyFile,
		   const std::function<void(const std::string &)> &use)
{
	int out[2];
	if (pipe(out) != 0)
	{
		check(false, "a pipe for the hub's output");
		return;
	}
	const pid_t pid = fork();
	if (pid == 0)
	{
		dup2(out[1], STDOUT_FILENO);
		close(out[0]);
		close(out[1]);
		alarm(60); // a test that dies must not leave the hub running
		execl(hubBin, hubBin, "--listen", "127.0.0.1:0", keyFile ? "--key-file" : nullptr, keyFile,
			  static_cast<char *>(nullptr));
		_exit(127);
	}
	close(out[1]);
	std::string line;
	for (char c = 0; line.size() < 200 && read(out[0], &c, 1) == 1 && c != '\n';)
		line += c;
	const std::string said = "ethhub listening on ";
	const unsigned long port =
		line.rfind(said, 0) == 0 ? std::strtoul(line.c_str() + said.size(), nullptr, 10) : 0;
	const bool started = port > 0 && port <= 65535;
	check(started, "the hub starts");
	if (started) use("127.0.0.1:" + std::to_string(port));
	if (pid > 0)
	{
		kill(pid, SIGTERM);
		waitpid(pid, nullptr, 0);
	}
	close(out[0]);
}
} // namespace

int main(int argc, char **argv)
{
	if (argc != 2 && argc != 5)
	{
		fprintf(stderr, "usage: eth-hub-it /path/to/ethhub [MAXIVMAC ROM SCRIPT]\n");
		return 2;
	}
	if (argc == 5)
	{
		const Guest guest{argv[2], argv[3], argv[4]};
		onHub(argv[1], nullptr, [&](const std::string &addr) { guestExchange(addr, guest); });
		printf("%s\n", failures ? "FAILED" : "ALL OK");
		return failures ? 1 : 0;
	}
	auto withKey = [](const char *keyFile) {
		return [keyFile](const std::string &addr) { exchange(addr.c_str(), keyFile); };
	};
	onHub(argv[1], nullptr, withKey(nullptr));

	char path[] = "/tmp/eth-hub-it-key-XXXXXX";
	const int fd = mkstemp(path); // mode 0600, as the hub requires
	const char key[] = "integration-test-shared-secret\n";
	const bool written = fd >= 0 && write(fd, key, sizeof key - 1) == sizeof key - 1;
	check(written, "a key file is written");
	if (written) onHub(argv[1], path, withKey(path));
	if (fd >= 0)
	{
		close(fd);
		unlink(path);
	}
	printf("%s\n", failures ? "FAILED" : "ALL OK");
	return failures ? 1 : 0;
}
