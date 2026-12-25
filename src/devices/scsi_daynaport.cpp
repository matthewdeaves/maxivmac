/*
	DaynaPORT SCSI/Link target.  See scsi_daynaport.h for provenance.

	Protocol logic derived from Mini vMac DaynaPORT fork by Mikhail Kandel,
	src/DAYNAPRT.h (GPL-2.0-only); donor repository and commits are listed in
	scsi_daynaport.h.
	SPDX-License-Identifier: GPL-2.0-only
*/

#include "devices/scsi_daynaport.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "core/diag.h"
#define SCSI_LOG(fmt, ...) DIAG(SCSI, fmt "\n", ##__VA_ARGS__)

namespace
{
uint32_t crc32(const uint8_t *p, size_t n)
{
	uint32_t crc = 0xFFFFFFFFu;
	while (n--)
	{
		crc ^= *p++;
		for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0);
	}
	return ~crc;
}

enum : uint8_t
{
	kTestUnitReady = 0x00,
	kRequestSense = 0x03,
	kRead = 0x08,
	kWrite = 0x0A,
	kInquiry = 0x12,
	kModeSense = 0x1A,
	kGetMac = 0x09,
	kSetMode = 0x0C,
	kSetMulticast = 0x0D,
	kEnable = 0x0E,
	kVendor80 = 0x80
};
constexpr size_t kReadHeader = 6; // size:2 + flags:4
// Low byte of the flags word in a READ record header: more frames follow.
// UNVERIFIED: 0x10 is what BlueSCSI-v2 (and the Mini vMac fork) use; PiSCSI's
// e_more_data_available may instead be 0x00000001.  Never checked against the
// real driver, which is why it only matters when frames queue up.
constexpr uint8_t kMoreFlag = 0x10;
constexpr uint8_t kIllegalRequest = 5;
constexpr uint8_t kNotReady = 2;
constexpr uint8_t kHardwareError = 4;

void bump(uint32_t &c)
{
	if (c != UINT32_MAX) c++;
}

std::string hex(std::span<const uint8_t> b)
{
	std::string s;
	char t[4];
	for (uint8_t x : b) // mull-ignore: cxx_init_const, log text only
	{
		snprintf(t, sizeof t, "%02X ", x); // mull-ignore: cxx_replace_scalar_call, log text only
		s += t;
	}
	// Mutant let through: log text only
	if (!s.empty()) s.pop_back(); // mull-ignore: cxx_remove_void_call, cxx_replace_scalar_call
	return s;
}
} // namespace

uint32_t DaynaPortTarget::rxDropped() const
{
	return uint32_t(std::min<uint64_t>(eth_->droppedFrames(), UINT32_MAX));
}

DaynaPortTarget::DaynaPortTarget(std::unique_ptr<EthernetBackend> eth, Mac mac, Options opt)
	: eth_(std::move(eth)), mac_(mac), defaultMac_(mac), opt_(opt)
{
}

scsi::Step DaynaPortTarget::dataIn(size_t n)
{
	if (!n) return done();
	scsi::Step s;
	s.kind = scsi::Step::DataIn;
	s.in = std::span<const uint8_t>(buf_.data(), n);
	return s;
}

scsi::Step DaynaPortTarget::dataOut(size_t n)
{
	length_ = n;
	if (!n) return done();
	scsi::Step s;
	s.kind = scsi::Step::DataOut;
	s.out = std::span<uint8_t>(buf_.data(), n);
	return s;
}

scsi::Step DaynaPortTarget::done()
{
	return scsi::Step{scsi::Step::StatusPhase, {}, {}, scsi::Status::Good};
}

scsi::Step DaynaPortTarget::error(uint8_t senseKey)
{
	sense_ = senseKey;
	return scsi::Step{scsi::Step::StatusPhase, {}, {}, scsi::Status::CheckCondition};
}

// Frames are dequeued when a READ is built, so a READ the bus never finishes
// (bus reset, ABORT, or a new command arriving) loses them.  The guest cannot
// have seen all of them; count them so the loss is not silent.
void DaynaPortTarget::loseInFlight()
{
	for (uint32_t i = 0; i < readFrames_; i++) bump(stats_.rxLost);
	readFrames_ = 0;
}

scsi::Step DaynaPortTarget::dataInDone()
{
	readFrames_ = 0; // the whole data phase went out
	return scsi::Step{scsi::Step::StatusPhase, {}, {}, scsi::Status::Good};
}

scsi::Step DaynaPortTarget::command(uint8_t lun, std::span<const uint8_t> cdb)
{
	loseInFlight();
	cdb_.fill(0); // mull-ignore: cxx_remove_void_call, every CDB has the six bytes that are read
	// Mutant let through: only a sanitizer sees it, the six bytes stay the same
	std::copy_n(cdb.begin(), // mull-ignore: cxx_replace_scalar_call
				std::min(cdb.size(), cdb_.size()), /* mull-ignore: cxx_replace_scalar_call */
				cdb_.begin()); // mull-ignore: cxx_replace_scalar_call
	// Sense data lasts until the next command, except INQUIRY and REQUEST SENSE
	// which leave it alone (SPC).
	if (cdb_[0] != kRequestSense && cdb_[0] != kInquiry) sense_ = 0;
	scsi::Step s = handle(lun);
	SCSI_LOG("dayna: lun %u CDB %s -> %s len %zu status %u", lun, hex(cdb).c_str(),
			 s.kind == scsi::Step::DataIn	 ? "DATA-IN"
			 : s.kind == scsi::Step::DataOut ? "DATA-OUT"
											 : "STATUS",
			 s.kind == scsi::Step::DataIn	 ? s.in.size()
			 : s.kind == scsi::Step::DataOut ? s.out.size()
											 : 0,
			 unsigned(s.status));
	return s;
}

// Over STYLE.md's complexity limit: the device's command table, one case each.
scsi::Step DaynaPortTarget::handle(uint8_t lun)
{
	const size_t size = (size_t(cdb_[3]) << 8) | cdb_[4];
	writeHeader_ = false;
	std::fill(buf_.begin(), buf_.end(), 0);
	if (lun != 0 && cdb_[0] != kInquiry) return error(kIllegalRequest);

	switch (cdb_[0])
	{
		case kTestUnitReady:
			// Present means ready; link state is not a SCSI condition.
			return done();
		case kRequestSense:
			return requestSense();
		case kInquiry:
			return inquiry(lun);
		case kRead:
			return read(size);
		case kGetMac:
			return getMac();
		case kWrite:
			return write(size);
		case kSetMode:
			// 0x40: set the adapter's MAC address (6 data bytes).
			if (cdb_[5] == 0x40)
			{
				if (cdb_[4] < 6) return error(kIllegalRequest);
				return dataOut(cdb_[4]);
			}
			return done();
		case kSetMulticast:
			return setMulticast(size);
		case kEnable:
			enabled_ = (cdb_[5] & 0x80) != 0;
			// Discard old packets on either transition, with bounded work.
			eth_->clear();
			return done();
		case kModeSense: // matches BlueSCSI's no-data MODE SENSE
		case kVendor80:
			return done();
		default:
			return error(kIllegalRequest);
	}
}

scsi::Step DaynaPortTarget::requestSense()
{
	// Dayna's zero-allocation REQUEST SENSE returns nine bytes.
	buf_[0] = 0x70;
	buf_[2] = sense_;
	buf_[7] = 1;
	sense_ = 0;
	return dataIn(cdb_[4] ? std::min<size_t>(cdb_[4], 9) : 9);
}

scsi::Step DaynaPortTarget::inquiry(uint8_t lun)
{
	if (cdb_[1] & 1) return error(kIllegalRequest);
	buf_[0] = lun ? 0x7F : 3;
	buf_[2] = 1;
	buf_[4] = 31;
	std::memcpy(buf_.data() + 8, "Dayna   SCSI/Link       2.0f", 28);
	return dataIn(std::min<size_t>(cdb_[4], 37));
}

// One record [size:2][flags:4][frame+FCS] per READ; with the multiFrame option,
// pack as many whole records as fit.  A frame that does not fit after others
// stays queued for the next READ; one that cannot fit at all is dropped.  The
// "more" flag is set in a record's header when another frame follows it (in
// this transfer or still queued), so the driver knows to keep reading.
scsi::Step DaynaPortTarget::read(size_t size)
{
	// The boot-time size-one probe must fail without a data phase.
	if (size < 6) return error(kIllegalRequest);
	const size_t room = std::min(size, buf_.size());
	size_t total = 0;
	size_t last = 0; // mull-ignore: cxx_init_const, read only after a record has set it
	while (enabled_ && eth_->linkUp())
	{
		if (total && !opt_.multiFrame) break;
		const size_t pk = eth_->peekSize();
		if (!pk) break;
		// Ethernet minimum excludes FCS; backends may omit padding.
		const size_t n = std::max<size_t>(pk, 60);
		const size_t rec = kReadHeader + n + 4;
		if (total + rec > room)
		{
			if (!total) dropUnreadable(size, rec);
			break; // otherwise the frame stays queued for the next READ
		}
		if (!takeRecord(total, pk, n)) continue;
		if (total) buf_[last + 5] |= kMoreFlag;
		last = total;
		total += rec;
	}
	if (total && eth_->peekSize()) buf_[last + 5] |= kMoreFlag;
	return dataIn(total ? total : kReadHeader);
}

// A frame that can never fit this READ.  Refusing it with CHECK CONDITION and
// leaving it queued would wedge receive: the driver never sends REQUEST SENSE
// and retries with the same length, so every later READ would fail the same
// way.  Drop it and answer with the empty (six-byte) header.
void DaynaPortTarget::dropUnreadable(size_t size, size_t rec)
{
	SCSI_LOG("dayna: READ of %zu bytes cannot hold a %zu byte record: frame dropped", size, rec);
	eth_->receive(std::span<uint8_t>(buf_.data() + kReadHeader, kEthMaxFrame));
	bump(stats_.rxOversize);
}

// Dequeue one frame of pk bytes into a record at buf_[at], padded to n.  False
// when it is not addressed to this adapter.
bool DaynaPortTarget::takeRecord(size_t at, size_t pk, size_t n)
{
	uint8_t *r = buf_.data() + at;
	eth_->receive(std::span<uint8_t>(r + kReadHeader, pk));
	std::fill(r + kReadHeader + pk, r + kReadHeader + n, 0); // pad
	if (!accepts(std::span<const uint8_t>(r + kReadHeader, pk)))
	{
		bump(stats_.rxFiltered);
		return false;
	}
	const uint32_t crc = crc32(r + kReadHeader, n);
	// (a fifth byte would land past the record, where nothing reads it)
	// Mutant let through: one byte too far is not seen by a test, only by a sanitizer
	for (int i = 0; i < 4; i++) /* mull-ignore: cxx_lt_to_le */
		r[kReadHeader + n + i] = uint8_t(crc >> (8 * i)); // mull-ignore: cxx_lt_to_le
	bump(stats_.rxFrames);
	readFrames_++;
	r[0] = uint8_t((n + 4) >> 8);
	r[1] = uint8_t(n + 4);
	return true;
}

// MAC, then three big-endian counters: frame alignment errors, CRC errors
// (neither can occur here) and frames lost.
scsi::Step DaynaPortTarget::getMac()
{
	std::copy(mac_.begin(), mac_.end(), buf_.begin());
	const uint32_t lost = rxDropped();
	// Mutant let through: byte 14 is zero below 16 million frames and byte 18 is not sent
	for (int i = 0; i < 4; i++) /* mull-ignore: cxx_init_const,cxx_lt_to_le */
		buf_[14 + i] = uint8_t(lost >> (24 - 8 * i)); // mull-ignore: cxx_init_const,cxx_lt_to_le
	// 18 = 6 (MAC) + 3 * 4 (counters): the record BlueSCSI-v2 calls
	// RETRIEVE_STATS.  Hardware returns all of it even for the diagnostics'
	// size-six CDB, and so does the donor.
	return dataIn(18);
}

scsi::Step DaynaPortTarget::write(size_t size)
{
	if (!enabled_) return error(kNotReady);
	if (cdb_[5] == 0)
	{
		if (size < kEthHeaderLen || size > kEthMaxFrame) return error(kIllegalRequest);
		return dataOut(size);
	}
	if (cdb_[5] == 0x80)
	{
		// Four-byte record headers; a zero-length record terminates.
		writeHeader_ = true;
		return dataOut(4);
	}
	return error(kIllegalRequest);
}

scsi::Step DaynaPortTarget::setMulticast(size_t size)
{
	// kBufSize is no multiple of 6, so size is never equal to it here.
	// Mutant let through: the limit is not a multiple of 6 and is refused either way
	if (size > kBufSize || size % 6) return error(kIllegalRequest); // mull-ignore: cxx_gt_to_ge
	if (!size) // no data phase: an empty list
	{
		length_ = 0; // mull-ignore: cxx_assign_const, one byte is no address either
		return dataOutDone();
	}
	return dataOut(size);
}

// Called after each complete DATA OUT record, not just at command end.
scsi::Step DaynaPortTarget::dataOutDone()
{
	const size_t n = length_;
	// taken before the record is handled, which may write over it
	std::string head;
	if (Diag().isEnabled(DiagSubsystem::SCSI))
		head = hex(std::span<const uint8_t>(buf_.data(), std::min<size_t>(n, 24)));
	scsi::Step s = handleDataOut();
	SCSI_LOG("dayna:   DATA-OUT record %zu bytes [%s%s] -> %s len %zu status %u", n, head.c_str(),
			 n > 24 ? " ..." : "",
			 s.kind == scsi::Step::DataIn	 ? "DATA-IN"
			 : s.kind == scsi::Step::DataOut ? "DATA-OUT"
											 : "STATUS",
			 s.kind == scsi::Step::DataOut ? s.out.size() : 0, unsigned(s.status));
	return s;
}

scsi::Step DaynaPortTarget::handleDataOut()
{
	if (cdb_[0] == kSetMode)
	{
		std::copy_n(buf_.begin(), 6, mac_.begin());
		SCSI_LOG("dayna: MAC set to %s", hex(std::span<const uint8_t>(mac_)).c_str());
		return done();
	}
	if (cdb_[0] == kSetMulticast)
	{
		multicast_.clear();
		allMulticast_ = length_ / 6 > kMaxMulticast;
		for (size_t i = 0; i < length_ / 6 && i < kMaxMulticast; i++)
		{
			Mac m;
			std::copy_n(buf_.begin() + i * 6, 6, m.begin());
			multicast_.push_back(m);
		}
		SCSI_LOG("dayna: %zu multicast addresses%s", length_ / 6,
				 allMulticast_ ? " (too many: accept all)" : "");
		return done();
	}
	if (cdb_[0] == kWrite)
	{
		if (writeHeader_)
		{
			const size_t n = (size_t(buf_[0]) << 8) | buf_[1];
			if (!n) return done();
			if (n < kEthHeaderLen || n > kEthMaxFrame) return error(kIllegalRequest);
			writeHeader_ = false;
			return dataOut(n);
		}
		// Cable unplugged: the frame goes nowhere, as on real hardware.
		if (!eth_->linkUp())
			bump(stats_.txDropped);
		else if (!eth_->send(std::span<const uint8_t>(buf_.data(), length_)))
		{
			bump(stats_.txDropped);
			return error(kHardwareError);
		}
		else
			bump(stats_.txFrames);
		if (cdb_[5] == 0x80)
		{
			writeHeader_ = true;
			return dataOut(4);
		}
	}
	return done();
}

bool DaynaPortTarget::accepts(std::span<const uint8_t> frame) const
{
	// Every backend queues whole frames (FrameQueue: 14 bytes or more).
	// Mutant let through: unreachable: the queue holds no frame under 14 bytes
	if (frame.size() < 6) return false; // mull-ignore: cxx_lt_to_le, cxx_replace_scalar_call
	const auto *d = frame.data();
	if (std::equal(mac_.begin(), mac_.end(), d)) return true;
	if (d[0] & 1) // group address
	{
		static constexpr Mac kBroadcast = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
		if (std::equal(kBroadcast.begin(), kBroadcast.end(), d)) return true;
		if (allMulticast_) return true;
		for (const Mac &m : multicast_)
			if (std::equal(m.begin(), m.end(), d)) return true;
	}
	return false;
}

// SCSI bus reset or BUS DEVICE RESET: back to the power-on state.  The
// adapter is disabled, the MAC override and multicast list are forgotten,
// pending frames and sense are lost and any transfer in flight is aborted.
// Statistics keep counting across a reset.
void DaynaPortTarget::busReset()
{
	loseInFlight();
	enabled_ = false;
	sense_ = 0;
	mac_ = defaultMac_;
	multicast_.clear();
	allMulticast_ = false;
	eth_->clear();
	SCSI_LOG("dayna: reset");
}

void DaynaPortTarget::abort()
{
	loseInFlight();
}

void DaynaPortTarget::tick()
{
	eth_->poll();
}
