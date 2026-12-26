/*
	test_guest_log_format — guest printf formatting for the clip/extfs log calls
*/
#include <doctest/doctest.h>
#include "core/guest_log_format.h"

static std::string fmt(const char *f, uint32_t a1 = 0, uint32_t a2 = 0)
{
	const uint32_t args[7] = {0, a1, a2, 0, 0, 0, 0};
	GuestStringReader rd{[](uint32_t a) { return "s" + std::to_string(a); },
						 [](uint32_t a) { return "p" + std::to_string(a); }};
	return formatGuestLog(f, args, rd);
}

TEST_CASE("guest log: zero-padded widths keep every digit")
{
	CHECK(fmt("%010x", 0x12345678) == "0012345678");
	CHECK(fmt("%08lx", 0xBEEF) == "0000beef");
	CHECK(fmt("%02x", 5) == "05");
	CHECK(fmt("%x", 0x1f) == "1f");
	CHECK(fmt("%-4d|", 7) == "7   |");
	CHECK(fmt("%X", 0xabc) == "ABC");
}

TEST_CASE("guest log: strings, literals and missing arguments")
{
	CHECK(fmt("a%%b %s %S", 3, 4) == "a%b s3 p4");
	CHECK(fmt("%q") == "%q");
}

TEST_CASE("guest log: absurd widths are capped, not honoured")
{
	/* must return promptly and never exceed the formatting buffer */
	CHECK(fmt("%.2000000000x", 1).size() < 32);
	CHECK(fmt("%99999999x", 1).size() < 32);
	/* a width past INT_MAX makes snprintf fail outright: only the cap keeps
	   this one formatting (FINDINGS F35) */
	CHECK(fmt("%2147483648x", 1) == std::string(19, ' '));
}

TEST_CASE("guest log: flags, width and precision reach the number")
{
	CHECK(fmt("%+d", 5) == "+5");
	CHECK(fmt("% d", 5) == " 5");
	CHECK(fmt("%#x", 255) == "0xff");
	CHECK(fmt("%.3d", 7) == "007");
	CHECK(fmt("%d %u", 0xFFFFFFFF, 0xFFFFFFFF) == "-1 4294967295");
	CHECK(fmt("%-----------5x|", 1) == "1    |"); // a flag counts once
}

TEST_CASE("guest log: a number in a specification keeps three digits")
{
	CHECK(fmt("%100x", 1) == std::string(19, ' '));
	CHECK(fmt("%2.100x", 1) == std::string(19, '0'));
	CHECK(fmt("%3000000000x", 1) == std::string(19, ' '));
	CHECK(fmt("%9999999999x", 1) == std::string(19, ' '));
}

TEST_CASE("guest log: a format that ends inside a specification")
{
	CHECK(fmt("a%") == "a");
	CHECK(fmt("a%5") == "a");
	CHECK(fmt("%l") == "%l");
	const std::string lead(50, 'a'); // nothing depends on where in the text it stands
	CHECK(fmt((lead + "%05x").c_str(), 1) == lead + "00001");
	CHECK(fmt((lead + "%lx").c_str(), 255) == lead + "ff");
	CHECK(fmt((lead + "%").c_str()) == lead);
	CHECK(fmt((lead + "%5").c_str()) == lead);
}

TEST_CASE("guest log: there are six arguments")
{
	const uint32_t args[7] = {0, 1, 2, 3, 4, 5, 6};
	CHECK(formatGuestLog("%u%u%u%u%u%u%u", args, GuestStringReader{}) == "123456<?>");
}

TEST_CASE("guest log: only a well formed specification reaches the number")
{
	CHECK(fmt("%#d", 5) == "5"); // '#' with d or u is undefined in C
	CHECK(fmt("%#u", 5) == "5");
	CHECK(fmt("%+u % x %+X", 5) == "5 0 0"); // as is '+' or ' ' with u, x or X
	CHECK(fmt("%1.2.3x", 5) == "%.3x");
	CHECK(fmt("%5-x", 5) == "%-x");
	CHECK(fmt("%..x", 5) == "%.x");
}
