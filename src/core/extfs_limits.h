/*
	extfs_limits.h — limits on what the guest may ask of the shared-drive host code
*/
#pragma once

#include <algorithm>
#include <cstdint>

/* Largest single read/write the host will buffer for the guest.  The count comes
   straight from the guest's ioReqCount (up to 4 GiB); a std::vector of that size
   is a host DoS. */
inline constexpr uint32_t kMaxForkTransfer = 64u * 1024 * 1024;

/* How many bytes one call moves; the guest is told as a short read or write. */
inline constexpr uint32_t forkTransferCount(uint32_t requested)
{
	return std::min(requested, kMaxForkTransfer);
}
