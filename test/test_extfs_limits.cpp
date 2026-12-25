/*
	test_extfs_limits — the cap on one shared-drive read or write (FINDINGS F34)
*/
#include <doctest/doctest.h>
#include "core/extfs_limits.h"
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
