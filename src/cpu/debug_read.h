/*
	debug_read.h -- guest memory as the debugger and the tracer read it.

	RAM, ROM and video memory only.  These reads never reach a device and
	never change the machine: reading a register of the serial chip resets
	it, and the program under test loses its network.  Everything that reads
	in order to show or to match goes through here; get_vm_* is for reads
	that are the guest's own.
*/
#pragma once

#include <cstdint>

struct ATTer;

// The host byte behind addr in this address translation list, or nullptr when
// addr is not memory.  Pure: the list is neither reordered nor changed.
const uint8_t *AttReadable(const ATTer *head, uint32_t addr);

// One byte of the running machine; false when addr is not memory.  (m68k.cpp)
bool peek_vm_byte(uint32_t addr, uint8_t &value);

// True when all of [addr, addr + len) is memory.
bool DbgReadable(uint32_t addr, uint32_t len);

// Big-endian reads; 0 where DbgReadable() says no, so ask it before showing one.
uint8_t DbgByte(uint32_t addr);
uint16_t DbgWord(uint32_t addr);
uint32_t DbgLong(uint32_t addr);
