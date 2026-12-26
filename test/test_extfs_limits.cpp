/*
	test_extfs_limits — the cap on one shared-drive read or write (FINDINGS F34)
*/
#include <doctest/doctest.h>
#include "core/extfs_limits.h"
#include "core/extn_extfs.h"
#include "storage/drive_manager.h"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>

TEST_CASE("extfs: one read or write moves at most 64 MiB, whatever the guest asks")
{
	CHECK(forkTransferCount(0) == 0);
	CHECK(forkTransferCount(512) == 512);
	CHECK(forkTransferCount(64u << 20) == 64u << 20);
	CHECK(forkTransferCount((64u << 20) + 1) == 64u << 20);
	CHECK(forkTransferCount(0xFFFFFFFFu) == 64u << 20);
}

namespace
{
/* Stands for the shared drive, and notes how large a buffer it was handed */
struct FakeVolume
{
	size_t asked = 0;
	int16_t readFork(uint32_t, uint32_t, std::span<uint8_t> buf, uint32_t &got)
	{
		asked = buf.size();
		got = 3;
		return 0;
	}
	int16_t writeFork(uint32_t, uint32_t, std::span<const uint8_t> data, uint32_t &written)
	{
		asked = data.size();
		written = static_cast<uint32_t>(data.size());
		return 0;
	}
};
} // namespace

TEST_CASE("extfs: a guest that asks to read 4 GiB gets a 64 MiB buffer and a short count")
{
	FakeVolume vol;
	uint32_t moved = 0, last = 0;
	const auto put = [&](uint32_t addr, uint8_t) { last = addr; };
	CHECK(readForkForGuest(vol, 1, 0, 0xFFFFFFFFu, 0x1000, put, moved) == 0);
	CHECK(vol.asked == kMaxForkTransfer);
	CHECK(moved == 3);
	CHECK(last == 0x1002);
}

TEST_CASE("extfs: a guest that asks to write 4 GiB hands over 64 MiB and no more")
{
	FakeVolume vol;
	uint32_t moved = 0, taken = 0;
	const auto get = [&](uint32_t) -> uint8_t { ++taken; return 0; };
	CHECK(writeForkForGuest(vol, 1, 0, 0xFFFFFFFFu, 0x1000, get, moved) == 0);
	CHECK(vol.asked == kMaxForkTransfer);
	CHECK(taken == kMaxForkTransfer);
	CHECK(moved == kMaxForkTransfer);
}

/* ── The guest's own calls (extn_extfs.cpp) ───────────── */

extern uint8_t g_ram[4096]; // test_stubs.cpp

namespace
{
constexpr uint16_t kRead = 0x205, kWrite = 0x211, kOpen = 0x232; // the guest's commands

/* A shared folder with one file of `size` zero bytes, opened by the guest */
struct OpenedFile
{
	std::filesystem::path dir = std::filesystem::temp_directory_path() / "maxivmac-extfs-4g";
	int slot = -1;
	uint32_t handle = 0;

	explicit OpenedFile(uintmax_t size)
	{
		std::filesystem::remove_all(dir);
		std::filesystem::create_directories(dir);
		std::ofstream(dir / "f").flush();
		std::filesystem::resize_file(dir / "f", size);
		slot = ExtFSMountDrive(dir);
		REQUIRE(slot >= 0);
		constexpr uint32_t pb = 64, name = 256;
		std::memset(g_ram, 0, sizeof(g_ram));
		g_ram[name] = 1;
		g_ram[name + 1] = 'f';
		g_ram[pb + 20] = name >> 8; // ioNamePtr, big-endian at 18
		g_ram[pb + 21] = name & 0xFF;
		const uint16_t drive = static_cast<uint16_t>(storage::kBaseDriveNum + slot);
		g_ram[pb + 22] = drive >> 8; // ioVRefNum
		g_ram[pb + 23] = drive & 0xFF;
		g_ram[pb + 27] = 3; // ioPermssn: read and write
		uint32_t reg[12] = {pb, 0};
		uint16_t result = 1;
		ExtnExtFSDispatch(kOpen, reg, result);
		REQUIRE(result == 0);
		handle = reg[0];
	}
	~OpenedFile()
	{
		ExtFSUnmountDrive(slot);
		std::filesystem::remove_all(dir);
	}
	/* count bytes moved, as the guest is told */
	uint32_t transfer(uint16_t cmd, uint32_t count)
	{
		uint32_t reg[12] = {handle, 0, count, 1024};
		uint16_t result = 1;
		ExtnExtFSDispatch(cmd, reg, result);
		CHECK(result == 0);
		return reg[0];
	}
};
} // namespace

TEST_CASE("extfs: the guest's read call moves at most 64 MiB of a 4 GiB request")
{
	OpenedFile f(kMaxForkTransfer + 4096);
	CHECK(f.transfer(kRead, 0xFFFFFFFFu) == kMaxForkTransfer);
}

TEST_CASE("extfs: the guest's write call moves at most 64 MiB of a 4 GiB request")
{
	OpenedFile f(0);
	CHECK(f.transfer(kWrite, 0xFFFFFFFFu) == kMaxForkTransfer);
	CHECK(std::filesystem::file_size(f.dir / "f") == kMaxForkTransfer);
}

TEST_CASE("extfs: after a restart a file the guest held for writing opens for writing")
{
	OpenedFile f(16);
	constexpr uint32_t pb = 64;
	const auto again = [&] {
		uint32_t reg[12] = {pb, 0};
		uint16_t result = 1;
		ExtnExtFSDispatch(kOpen, reg, result);
		return result;
	};
	CHECK(again() != 0); /* one writer at a time */
	ExtFSReset();
	CHECK(again() == 0);
}
