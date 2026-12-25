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
