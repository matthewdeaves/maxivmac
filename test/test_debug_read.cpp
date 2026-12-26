/* The debugger's reads (cpu/debug_read.h) reach memory and nothing else. */
#include <doctest/doctest.h>

#include "core/common.h"
#include "core/machine.h"
#include "cpu/debug_read.h"

#include <cstring>

namespace
{

ATTer region(uint32_t at, uint32_t access, uint8_t *base, ATTer *next)
{
	ATTer a{};
	a.Next = next;
	a.cmpmask = 0x00FF0000;
	a.cmpvalu = at;
	a.usemask = 0x0F;
	a.usebase = base;
	a.Access = access;
	return a;
}

} // namespace

TEST_CASE("debug reads: RAM and ROM are read, a device and an ntfy region are not")
{
	uint8_t ram[16] = {0x11, 0x22};
	/* the map of a compact Mac in small: VIA, SCC, a ROM that waits for its
	   first access to end the overlay, RAM, and the guard that matches all */
	ATTer guard = region(0, 0, nullptr, nullptr);
	guard.cmpmask = 0;
	ATTer low = region(0, kATTA_readwritereadymask, ram, &guard);
	ATTer overlay = region(0x00400000, kATTA_ntfymask, nullptr, &low);
	ATTer scc = region(0x009F0000, kATTA_mmdvmask, nullptr, &overlay);
	ATTer via = region(0x00EF0000, kATTA_mmdvmask, nullptr, &scc);
	ATTer before[] = {guard, low, overlay, scc, via};

	REQUIRE(AttReadable(&via, 1) != nullptr);
	CHECK(*AttReadable(&via, 1) == 0x22);
	CHECK(AttReadable(&via, 0x009FFFF8) == nullptr);
	CHECK(AttReadable(&via, 0x00EFE1FE) == nullptr);
	CHECK(AttReadable(&via, 0x00400000) == nullptr);
	CHECK(AttReadable(&via, 0x00E2B900) == nullptr);
	CHECK(AttReadable(nullptr, 0) == nullptr);

	const ATTer after[] = {guard, low, overlay, scc, via};
	CHECK(std::memcmp(before, after, sizeof(before)) == 0);
}

TEST_CASE("debug reads: a word that leaves memory is not memory")
{
	/* test_stubs.cpp: memory is 4096 bytes */
	CHECK(DbgReadable(4092, 4));
	CHECK_FALSE(DbgReadable(4093, 4));
	CHECK(DbgLong(4093) == 0);
	CHECK(DbgWord(4096) == 0);
}
