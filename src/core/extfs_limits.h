/*
	extfs_limits.h — limits on what the guest may ask of the shared-drive host code
*/
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

/* Largest single read/write the host will buffer for the guest.  The count comes
   straight from the guest's ioReqCount (up to 4 GiB); a std::vector of that size
   is a host DoS. */
inline constexpr uint32_t kMaxForkTransfer = 64u * 1024 * 1024;

/* How many bytes one call moves; the guest is told as a short read or write. */
inline constexpr uint32_t forkTransferCount(uint32_t requested)
{
	return std::min(requested, kMaxForkTransfer);
}

/* The body of the guest's read and write calls, which alone size a host buffer
   by the guest's count.  `Volume` is storage::HostVolume (a fake in the tests);
   `moved` is what the guest is told, and is set only on success. */
template <class Volume, class PutByte>
auto readForkForGuest(Volume &vol, uint32_t fork, uint32_t offset, uint32_t requested,
					  uint32_t guestBuf, PutByte put, uint32_t &moved)
{
	std::vector<uint8_t> buf(forkTransferCount(requested));
	uint32_t got = 0;
	const auto err = vol.readFork(fork, offset, buf, got);
	if (err != 0) return err;
	for (uint32_t i = 0; i < got; i++)
		put(guestBuf + i, buf[i]);
	moved = got;
	return err;
}

template <class Volume, class GetByte>
auto writeForkForGuest(Volume &vol, uint32_t fork, uint32_t offset, uint32_t requested,
					   uint32_t guestBuf, GetByte get, uint32_t &moved)
{
	std::vector<uint8_t> data(forkTransferCount(requested));
	for (uint32_t i = 0; i < data.size(); i++)
		data[i] = get(guestBuf + i);
	uint32_t written = 0;
	const auto err = vol.writeFork(fork, offset, data, written);
	if (err == 0) moved = written;
	return err;
}
