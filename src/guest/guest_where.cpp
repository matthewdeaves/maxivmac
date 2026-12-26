/*
	guest_where.cpp — see guest_where.h.
*/
#include "guest/guest_where.h"

#include <cstdio>

namespace guest
{
namespace
{
/* Low-memory globals */
constexpr uint32_t kCurApRefNum = 0x0900; // INTEGER
constexpr uint32_t kCurApName = 0x0910;	  // Str31
constexpr uint32_t kTopMapHndl = 0x0A50;  // Handle to the newest resource map

constexpr uint32_t kAddrMask = 0x00FFFFFF;	// master pointers keep flags up top
constexpr uint32_t kCodeType = 0x434F4445; // 'CODE'
constexpr uint32_t kMaxScan = 32 * 1024;	// no procedure is longer than this

// Big-endian reads; `ok` goes false for good at the first refused byte.
struct Memory
{
	const ByteReader &read;
	bool ok = true;

	uint32_t get(uint32_t addr, int bytes)
	{
		uint32_t v = 0;
		for (int i = 0; i < bytes; ++i)
		{
			uint8_t b = 0;
			if (!ok || !read((addr + uint32_t(i)) & kAddrMask, b))
			{
				ok = false;
				return 0;
			}
			v = (v << 8) | b;
		}
		return v;
	}
	uint32_t pointer(uint32_t addr) { return get(addr, 4) & kAddrMask; }
};

std::string applicationName(const ByteReader &read)
{
	Memory m{read};
	const uint32_t len = m.get(kCurApName, 1);
	if (!m.ok || len < 1 || len > 31) return {};
	std::string name;
	for (uint32_t i = 1; i <= len; ++i)
	{
		const uint32_t c = m.get(kCurApName + i, 1);
		if (!m.ok || c < 0x20 || c == 0x7F) return {};
		name += c < 0x80 ? char(c) : '?';
	}
	return name;
}

struct Segment
{
	int id = 0;
	uint32_t start = 0;
	uint32_t length = 0; // 0: none found
};

// Logical size of the relocatable block at `data` (24-bit Memory Manager), or 0.
uint32_t blockLength(Memory &m, uint32_t data)
{
	if (data < 8) return 0;
	const uint32_t header = m.get(data - 8, 4);
	const uint32_t tag = header >> 30, correction = (header >> 24) & 0x0F,
				   physical = header & kAddrMask;
	if (!m.ok || tag != 2 || physical < 8 + correction) return 0;
	return physical - 8 - correction;
}

// The loaded CODE segment of the resource map at `map` that holds pc.
Segment codeSegmentIn(Memory &m, uint32_t map, uint32_t pc)
{
	const uint32_t types = map + m.get(map + 24, 2);
	const uint32_t typeCount = (m.get(types, 2) + 1) & 0xFFFF;
	for (uint32_t t = 0; m.ok && t < typeCount && t < 256; ++t)
	{
		const uint32_t entry = types + 2 + t * 8;
		if (m.get(entry, 4) != kCodeType) continue;
		const uint32_t count = (m.get(entry + 4, 2) + 1) & 0xFFFF;
		const uint32_t refs = types + m.get(entry + 6, 2);
		for (uint32_t r = 0; m.ok && r < count && r < 1024; ++r)
		{
			const uint32_t ref = refs + r * 12;
			const uint32_t handle = m.pointer(ref + 8);
			if (!m.ok || handle == 0) continue; // not loaded
			const uint32_t data = m.pointer(handle);
			const uint32_t length = data ? blockLength(m, data) : 0;
			if (m.ok && pc >= data && pc - data < length)
				return {int16_t(m.get(ref, 2)), data, length};
		}
	}
	return {};
}

Segment findSegment(uint32_t pc, const ByteReader &read)
{
	Memory m{read};
	const uint32_t appFile = m.get(kCurApRefNum, 2);
	uint32_t mapHandle = m.pointer(kTopMapHndl);
	for (int maps = 0; m.ok && mapHandle != 0 && maps < 64; ++maps)
	{
		const uint32_t map = m.pointer(mapHandle);
		if (!m.ok || map == 0) break;
		if (m.get(map + 20, 2) == appFile) return codeSegmentIn(m, map, pc);
		mapHandle = m.pointer(map + 16);
	}
	return {};
}

bool isNameChar(uint32_t c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
		   c == '%' || c == '.' || c == ':';
}

// A name in MacsBug's variable-length form, `first` being its first byte.
std::string variableName(Memory &m, uint32_t at, uint32_t end, uint32_t first)
{
	std::string name;
	uint32_t len = first & 0x1F, p = at + 1;
	if (len == 0) len = m.get(p++, 1);
	if (len == 0 || p + len > end) return {};
	for (uint32_t i = 0; i < len; ++i)
	{
		const uint32_t c = m.get(p + i, 1);
		if (!m.ok || !isNameChar(c)) return {};
		name += char(c);
	}
	return name;
}

// The MacsBug symbol at `at`, in either the variable or the fixed 8/16 form.
std::string macsBugName(Memory &m, uint32_t at, uint32_t end)
{
	std::string name;
	const uint32_t first = m.get(at, 1);
	if (!m.ok || first < 0x80) return {};
	if (first < 0xA0) return variableName(m, at, end, first);
	const uint32_t len = (m.get(at + 1, 1) & 0x80) ? 16 : 8;
	if (at + len > end) return {};
	for (uint32_t i = 0; i < len; ++i)
	{
		const uint32_t c = m.get(at + i, 1) & 0x7F;
		if (!m.ok || (!isNameChar(c) && c != ' ')) return {};
		name += char(c);
	}
	while (!name.empty() && name.back() == ' ')
		name.pop_back();
	return name;
}

// The name of the LINK A6 procedure holding pc: the one after the next
// UNLK A6 + return, provided no other procedure starts first.
std::string procedureName(uint32_t pc, const Segment &seg, const ByteReader &read)
{
	Memory m{read};
	const uint32_t end = seg.start + seg.length;
	for (uint32_t at = (pc + 1) & ~1u; at + 4 <= end && at - pc < kMaxScan; at += 2)
	{
		const uint32_t op = m.get(at, 2);
		if (!m.ok || (op == 0x4E56 && at != pc)) break; // LINK A6
		if (op != 0x4E5E) continue;						  // UNLK A6
		const uint32_t ret = m.get(at + 2, 2);
		if (ret == 0x4E75 || ret == 0x4ED0) return macsBugName(m, at + 4, end); // RTS, JMP (A0)
		if (ret == 0x4E74) return macsBugName(m, at + 6, end);				   // RTD #n
	}
	return {};
}
} // namespace

std::string DescribeCodeAddress(uint32_t pc, const ByteReader &read)
{
	pc &= kAddrMask;
	std::string out;
	const std::string app = applicationName(read);
	if (app.empty()) return out;
	out = "; running application \"" + app + "\"";

	const Segment seg = findSegment(pc, read);
	if (seg.length == 0) return out;
	char buf[48];
	std::snprintf(buf, sizeof buf, "; CODE %d +$%04X", seg.id, pc - seg.start);
	out += buf;

	const std::string proc = procedureName(pc, seg, read);
	if (!proc.empty()) out += "; procedure " + proc;
	return out;
}

} // namespace guest
