/*
	test_extfs_limits — the cap on one shared-drive read or write (FINDINGS F34)
*/
#include <doctest/doctest.h>
#include "core/extfs_limits.h"

TEST_CASE("extfs: one read or write moves at most 64 MiB, whatever the guest asks")
{
	CHECK(forkTransferCount(0) == 0);
	CHECK(forkTransferCount(512) == 512);
	CHECK(forkTransferCount(64u << 20) == 64u << 20);
	CHECK(forkTransferCount((64u << 20) + 1) == 64u << 20);
	CHECK(forkTransferCount(0xFFFFFFFFu) == 64u << 20);
}
