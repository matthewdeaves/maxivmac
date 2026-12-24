/*
	guest_where.h — say which guest code an address belongs to, for reports
	(--report-odd-access).

	Reads only what the caller's reader allows (RAM), and leaves out anything
	it cannot establish rather than guessing.
*/
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace guest
{

// Reads one guest byte; false if the address is not plain memory.
using ByteReader = std::function<bool(uint32_t addr, uint8_t &value)>;

/*
	For a 24-bit machine: a suffix such as
	    ; running application "Demo"; CODE 3 +$01A2; procedure DRAWMAP
	Each part is present only when known:
	  - the application from CurApName;
	  - the segment when pc lies inside a CODE resource of that application,
	    found through the Resource Manager's maps (the offset counts from the
	    start of the resource);
	  - the procedure from the MacsBug name after its UNLK A6 and return.
*/
std::string DescribeCodeAddress(uint32_t pc, const ByteReader &read);

} // namespace guest
