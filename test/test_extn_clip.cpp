/*
	The clipboard commands take addresses, sizes and counts from the guest.
	The host's clipboard is a stub here.
*/
#include <doctest/doctest.h>
#include "core/extn_clip.h"
#include "core/extn_clip_pict.h"
#include "platform/host_pasteboard.h"

#include <cstring>

extern uint8_t g_ram[4096];

static int s_images = 0;
static uint32_t s_textLen = 0;

HostPasteboard &GetHostPasteboard()
{
	static HostPasteboard pb;
	return pb;
}
bool HostPasteboard::hasImage(int *, int *) const
{
	return false;
}
std::vector<uint8_t> HostPasteboard::getImageRGBA(int *, int *) const
{
	return {};
}
std::string HostPasteboard::getTextMacRoman() const
{
	return {};
}
bool HostPasteboard::hasText() const
{
	return false;
}
void HostPasteboard::setText(const uint8_t *, uint32_t len)
{
	s_textLen = len;
}
void HostPasteboard::setImage(const uint8_t *, size_t)
{
	s_images++;
}

namespace
{

void put16(uint32_t a, uint16_t v)
{
	g_ram[a] = static_cast<uint8_t>(v >> 8);
	g_ram[a + 1] = static_cast<uint8_t>(v);
}

// A BitMap (depth 1) or PixMap at address 0, pixels from address 64.
uint16_t exportPass(uint32_t pass, int rowBytes, int width, int height, int depth)
{
	std::memset(g_ram, 0, sizeof(g_ram));
	g_ram[3] = 64;
	put16(4, static_cast<uint16_t>(rowBytes | (depth == 1 ? 0 : 0x8000)));
	put16(10, static_cast<uint16_t>(height));
	put16(12, static_cast<uint16_t>(width));
	put16(34, static_cast<uint16_t>(depth));
	uint32_t param[8] = {0, pass};
	uint16_t result = 99;
	HandlePictExport(param, result);
	return result;
}

} // namespace

TEST_CASE("PictExport takes two passes of one shape")
{
	ExtnPictReset();
	const int before = s_images;
	CHECK(exportPass(0, 2, 8, 2, 1) == 0);
	CHECK(exportPass(1, 2, 8, 2, 1) == 0);
	CHECK(exportPass(0, 16, 4, 2, 32) == 0);
	CHECK(exportPass(1, 16, 4, 2, 32) == 0);
	CHECK(s_images == before + 2);
}

TEST_CASE("PictExport refuses a shape that would be read past its end")
{
	ExtnPictReset();
	const int before = s_images;
	CHECK(exportPass(0, 2, 8, -10, 1) == 1); // bottom above top
	CHECK(exportPass(0, 2, 100, 2, 1) == 1); // rows too short for the width
	CHECK(exportPass(0, 4, 4, 2, 8) == 1);	 // a depth that is not drawn
	CHECK(exportPass(0, 8, 4, 2, 32) == 1);
	CHECK(exportPass(0, 0x3FFC, 4000, 32767, 32) == 1); // half a gigabyte

	// the second pass may not differ from the first
	CHECK(exportPass(0, 2, 8, 2, 1) == 0);
	CHECK(exportPass(1, 4, 8, 2, 1) == 1);
	CHECK(exportPass(0, 16, 4, 2, 32) == 0);
	CHECK(exportPass(1, 2, 4, 2, 1) == 1);
	CHECK(s_images == before);
}

TEST_CASE("ClipExport refuses more than a clipboard holds")
{
	s_textLen = 0;
	uint32_t param[8] = {0, (64u << 20) + 1};
	uint16_t result = 0;
	ExtnClipDispatch(0x101, param, result);
	CHECK(result != 0);
	CHECK(s_textLen == 0);
}
