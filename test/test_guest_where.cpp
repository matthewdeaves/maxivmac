// guest_where: naming the code behind an address, from a made-up 24-bit Mac.
#include <doctest/doctest.h>

#include <cstring>
#include <vector>

#include "guest/guest_where.h"

namespace
{
struct FakeMac
{
	std::vector<uint8_t> ram = std::vector<uint8_t>(0x8000, 0);

	void put(uint32_t at, uint32_t value, int bytes)
	{
		for (int i = 0; i < bytes; ++i)
			ram[at + uint32_t(i)] = uint8_t(value >> (8 * (bytes - 1 - i)));
	}
	void text(uint32_t at, const char *s) { std::memcpy(&ram[at], s, std::strlen(s)); }

	std::string describe(uint32_t pc) const
	{
		return guest::DescribeCodeAddress(pc, [this](uint32_t a, uint8_t &v) {
			if (a >= ram.size()) return false;
			v = ram[a];
			return true;
		});
	}

	// An application "Demo" (refnum 2) with CODE 3 at $3000: one procedure
	// DRAWMAP (LINK, NOP, UNLK, RTS), then a second one without a name.
	FakeMac()
	{
		put(0x910, 4, 1);
		text(0x911, "Demo");
		put(0x900, 2, 2);
		put(0xA50, 0x1000, 4);	   // TopMapHndl
		put(0x1000, 0x1100, 4);	   // -> a system map first
		put(0x1100 + 20, 0, 2);
		put(0x1100 + 16, 0x1004, 4); // next map's handle
		put(0x1004, 0x1200, 4);
		put(0x1200 + 20, 2, 2); // the application's map
		put(0x1200 + 24, 28, 2);
		const uint32_t types = 0x1200 + 28;
		put(types, 0, 2); // one type
		text(types + 2, "CODE");
		put(types + 6, 0, 2);  // one resource
		put(types + 8, 10, 2); // its reference list
		put(types + 10, 3, 2); // ID 3
		put(types + 10 + 8, 0x1008, 4);
		put(0x1008, 0xA0003000, 4); // master pointer, locked flag set

		put(0x3000 - 8, 0x80000000u | (8 + 0x40), 4); // relocatable, 64 bytes
		put(0x3004, 0x4E560000, 4);					  // LINK A6,#0
		put(0x3008, 0x4E71, 2);						  // NOP
		put(0x300A, 0x4E5E4E75, 4);					  // UNLK A6; RTS
		put(0x300E, 0x87, 1);
		text(0x300F, "DRAWMAP");
		put(0x3016, 0x4E560000, 4);
		put(0x301A, 0x4E5E4E75, 4);
	}
};
} // namespace

TEST_CASE("guest where: application, segment and procedure")
{
	FakeMac mac;
	CHECK(mac.describe(0x3008) ==
		  "; running application \"Demo\"; CODE 3 +$0008; procedure DRAWMAP");

	// Fixed eight-character names, as older compilers wrote them.
	mac.text(0x300E, "DRAWIT  ");
	mac.ram[0x300E] |= 0x80;
	CHECK(mac.describe(0x3008) ==
		  "; running application \"Demo\"; CODE 3 +$0008; procedure DRAWIT");
}

TEST_CASE("guest where: nothing is said that is not known")
{
	FakeMac mac;
	// The second procedure has no name after it; code before a LINK is not in it.
	CHECK(mac.describe(0x301A) == "; running application \"Demo\"; CODE 3 +$001A");
	CHECK(mac.describe(0x3000) == "; running application \"Demo\"; CODE 3 +$0000");
	// Outside every CODE resource (ROM, system heap, past the block).
	CHECK(mac.describe(0x3040) == "; running application \"Demo\"");
	CHECK(mac.describe(0x400123) == "; running application \"Demo\"");
	// A damaged map chain must not run away.
	mac.put(0x1100 + 16, 0x1000, 4);
	CHECK(mac.describe(0x3008) == "; running application \"Demo\"");
	// No application yet: low memory still filled with $FF.
	mac.put(0x910, 0xFF, 1);
	CHECK(mac.describe(0x3008).empty());
}

namespace
{
const std::string kInCode = "; running application \"Demo\"; CODE 3 +$0008";
}

TEST_CASE("guest where: an application name is 1 to 31 printable characters")
{
	FakeMac mac;
	auto named = [&mac](uint8_t len) {
		mac.ram[0x910] = len;
		return mac.describe(0x400000);
	};
	for (uint32_t i = 1; i <= 32; ++i)
		mac.ram[0x910 + i] = 'a';
	CHECK(named(0).empty());
	CHECK(named(32).empty());
	CHECK(named(1) == "; running application \"a\"");
	CHECK(named(31) == "; running application \"" + std::string(31, 'a') + "\"");
	mac.ram[0x911] = 0x20; // a blank is printable, what is below it is not
	CHECK(named(1) == "; running application \" \"");
	mac.ram[0x911] = 0x1F;
	CHECK(named(1).empty());
	mac.ram[0x911] = 0x7F;
	CHECK(named(1).empty());
	mac.ram[0x911] = 0x7E;
	CHECK(named(1) == "; running application \"~\"");
	mac.ram[0x911] = 0x80; // MacRoman beyond ASCII is not guessed at
	CHECK(named(1) == "; running application \"?\"");
}

TEST_CASE("guest where: only a relocatable block, with its size correction, holds code")
{
	FakeMac mac;
	mac.put(0x3000 - 8, 0x40000000u | (8 + 0x40), 4); // not relocatable
	CHECK(mac.describe(0x3008) == "; running application \"Demo\"");
	mac.put(0x3000 - 8, 0xC0000000u | (8 + 0x40), 4);
	CHECK(mac.describe(0x3008) == "; running application \"Demo\"");
	mac.put(0x3000 - 8, 0x84000000u | (8 + 0x40), 4); // 4 bytes of the 64 unused
	CHECK(mac.describe(0x303A) == "; running application \"Demo\"; CODE 3 +$003A");
	CHECK(mac.describe(0x303C) == "; running application \"Demo\"");
	mac.put(0x3000 - 8, 0x88000000u | 12, 4); // the header alone is more than there is
	CHECK(mac.describe(0x3008) == "; running application \"Demo\"");
}

TEST_CASE("guest where: every way a procedure ends, and both lengths of fixed name")
{
	FakeMac mac;
	mac.put(0x300C, 0x4ED0, 2); // UNLK A6; JMP (A0)
	CHECK(mac.describe(0x3008) == kInCode + "; procedure DRAWMAP");
	mac.put(0x300C, 0x4E740004, 4); // UNLK A6; RTD #4: the name is two bytes on
	mac.put(0x3010, 0x87, 1);
	mac.text(0x3011, "AFTRRTD");
	CHECK(mac.describe(0x3008) == kInCode + "; procedure AFTRRTD");
	mac.put(0x300C, 0x4E71, 2); // UNLK A6 with no return after it
	CHECK(mac.describe(0x3008) == kInCode);

	mac.put(0x300C, 0x4E75, 2);
	mac.text(0x300E, "SIXTEEN_CHARS_16"); // two high bits: 8 and 8 characters
	mac.ram[0x300E] |= 0x80;
	mac.ram[0x300F] |= 0x80;
	CHECK(mac.describe(0x3008) == kInCode + "; procedure SIXTEEN_CHARS_16");
	mac.ram[0x3015] = 0x01; // no name has this in it
	CHECK(mac.describe(0x3008) == kInCode);
}

TEST_CASE("guest where: no procedure is searched for further than 32K")
{
	FakeMac mac;
	mac.ram.resize(0x20000, 0);
	mac.put(0x3000 - 8, 0x80000000u | (8 + 0x10000), 4);
	for (uint32_t at = 0x3008; at < 0x3008 + 0x8000; at += 2)
		mac.put(at, 0x4E71, 2);
	auto endingAt = [&mac](uint32_t at) {
		mac.put(at, 0x4E5E4E75, 4);
		mac.put(at + 4, 0x83, 1);
		mac.text(at + 5, "FAR");
		const std::string said = mac.describe(0x3008);
		mac.put(at, 0x4E714E71, 4);
		mac.put(at + 4, 0x4E714E71, 4);
		return said.find("procedure FAR") != std::string::npos;
	};
	CHECK(endingAt(0x3008 + 0x8000 - 2));
	CHECK_FALSE(endingAt(0x3008 + 0x8000));
}

TEST_CASE("guest where: a byte that cannot be read ends it with what is known")
{
	FakeMac mac;
	for (const uint32_t refused : {0x910u, 0x912u})
	{
		CAPTURE(refused);
		CHECK(guest::DescribeCodeAddress(0x3008, [&](uint32_t a, uint8_t &v) {
				  v = mac.ram[a];
				  return a != refused;
			  }).empty());
	}
	// in the name after the procedure: the segment is still said
	CHECK(guest::DescribeCodeAddress(0x3008, [&](uint32_t a, uint8_t &v) {
			  v = mac.ram[a];
			  return a != 0x3011;
		  }) == kInCode);
	mac.put(0x3000 - 8, 0x80000000u | (8 + 0x40), 4);
	CHECK(guest::DescribeCodeAddress(0x3008, [&](uint32_t a, uint8_t &v) {
			  v = mac.ram[a];
			  return a != 0x900;
		  }) == "; running application \"Demo\"");
}
