/*
	debug_read.cpp -- reads that cannot disturb the machine (see debug_read.h)
*/
#include "cpu/debug_read.h"

#include "core/machine.h"

const uint8_t *AttReadable(const ATTer *head, uint32_t addr)
{
	for (const ATTer *p = head; p != nullptr; p = p->Next)
	{
		if ((addr & p->cmpmask) != p->cmpvalu) continue;
		/* a device, or an access that would change the map: not memory */
		if ((p->Access & kATTA_readreadymask) == 0) return nullptr;
		return p->usebase + (addr & p->usemask);
	}
	return nullptr;
}

/* false, and value 0, unless every byte is memory */
static bool DbgBytes(uint32_t addr, uint32_t count, uint32_t &value)
{
	value = 0;
	for (uint32_t i = 0; i < count; ++i)
	{
		uint8_t b = 0;
		if (!peek_vm_byte(addr + i, b))
		{
			value = 0;
			return false;
		}
		value = (value << 8) | b;
	}
	return true;
}

bool DbgReadable(uint32_t addr, uint32_t len)
{
	uint8_t b = 0;
	for (uint32_t i = 0; i < len; ++i)
		if (!peek_vm_byte(addr + i, b)) return false;
	return true;
}

uint8_t DbgByte(uint32_t addr)
{
	uint32_t v = 0;
	DbgBytes(addr, 1, v);
	return static_cast<uint8_t>(v);
}

uint16_t DbgWord(uint32_t addr)
{
	uint32_t v = 0;
	DbgBytes(addr, 2, v);
	return static_cast<uint16_t>(v);
}

uint32_t DbgLong(uint32_t addr)
{
	uint32_t v = 0;
	DbgBytes(addr, 4, v);
	return v;
}
