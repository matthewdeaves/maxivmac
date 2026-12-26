// DiskSnapshots: writes go to a throw-away copy, never to the image.
#include <doctest/doctest.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

#include "storage/disk_snapshot.h"

#ifndef _WIN32
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace
{
namespace fs = std::filesystem;

std::string slurp(const fs::path &p)
{
	std::ifstream in(p, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in), {});
}

struct TempImage
{
	fs::path path = fs::temp_directory_path() /
					("maxivmac_snap_" + std::to_string(std::random_device{}()) + ".img");
	TempImage()
	{
		std::ofstream(path, std::ios::binary) << "ABCDEFGH";
	}
	~TempImage() { std::error_code ec; fs::remove(path, ec); }
};
} // namespace

TEST_CASE("disk snapshot: writes do not reach the original image")
{
	TempImage img;
	std::string err;
	{
		DiskSnapshots snaps;
		FILE *f = snaps.open(img.path.string(), &err);
		REQUIRE(f != nullptr);
		fseek(f, 2, SEEK_SET);
		fwrite("zz", 1, 2, f);
		fclose(f);
	}
	CHECK(slurp(img.path) == "ABCDEFGH");
}

TEST_CASE("disk snapshot: changes survive eject and re-insert within one run")
{
	TempImage img;
	std::string err;
	DiskSnapshots snaps;
	FILE *f = snaps.open(img.path.string(), &err);
	REQUIRE(f != nullptr);
	fseek(f, 0, SEEK_SET);
	fwrite("xy", 1, 2, f);
	fclose(f);

	FILE *g = snaps.open(img.path.string(), &err);
	REQUIRE(g != nullptr);
	char buf[9] = {};
	fseek(g, 0, SEEK_SET);
	CHECK(fread(buf, 1, 8, g) == 8);
	CHECK(std::string(buf) == "xyCDEFGH");
	fclose(g);
	CHECK(slurp(img.path) == "ABCDEFGH");
}

TEST_CASE("disk snapshot: the same image under another name is the same copy")
{
	// A guest restart re-inserts a disk by its absolute path.
	TempImage img;
	std::string err;
	DiskSnapshots snaps;
	const fs::path other = img.path.parent_path() / "." / img.path.filename();
	FILE *f = snaps.open(other.string(), &err);
	REQUIRE(f != nullptr);
	fseek(f, 0, SEEK_SET);
	fwrite("xy", 1, 2, f);
	fclose(f);
	FILE *g = snaps.open(img.path.string(), &err);
	REQUIRE(g != nullptr);
	char buf[9] = {};
	fseek(g, 0, SEEK_SET);
	CHECK(fread(buf, 1, 8, g) == 8);
	CHECK(std::string(buf) == "xyCDEFGH");
	fclose(g);
}

TEST_CASE("disk snapshot: every run starts from the original image")
{
	TempImage img;
	std::string err;
	for (int run = 0; run < 2; run++)
	{
		DiskSnapshots snaps;
		FILE *f = snaps.open(img.path.string(), &err);
		REQUIRE(f != nullptr);
		char buf[3] = {};
		fseek(f, 0, SEEK_SET);
		CHECK(fread(buf, 1, 2, f) == 2);
		CHECK(std::string(buf) == "AB");
		fseek(f, 0, SEEK_SET);
		fwrite("QQ", 1, 2, f);
		fclose(f);
	}
}

TEST_CASE("disk snapshot: a missing image reports an error")
{
	DiskSnapshots snaps;
	std::string err;
	CHECK(snaps.open("/nonexistent/dir/no.img", &err) == nullptr);
	CHECK_FALSE(err.empty());
}

TEST_CASE("disk snapshot: an image longer than one read is copied whole")
{
	TempImage img;
	std::string whole(200'000, '\0');
	for (size_t i = 0; i < whole.size(); i++) whole[i] = static_cast<char>(i * 31 + i / 65536);
	std::ofstream(img.path, std::ios::binary) << whole;
	DiskSnapshots snaps;
	std::string err;
	FILE *f = snaps.open(img.path.string(), &err);
	REQUIRE(f != nullptr);
	std::string got(whole.size() + 1, '\0');
	fseek(f, 0, SEEK_SET);
	got.resize(fread(got.data(), 1, got.size(), f));
	CHECK(got == whole);
	fclose(f);
}

#ifndef _WIN32
TEST_CASE("disk snapshot: inserting again makes no second copy")
{
	TempImage img;
	std::string err;
	DiskSnapshots snaps;
	auto insert = [&] {
		FILE *f = snaps.open(img.path.string(), &err);
		REQUIRE(f != nullptr);
		fclose(f);
		int held = 0; // descriptors in use: a second copy would hold one more
		for (int fd = 0; fd < 1024; fd++) held += fcntl(fd, F_GETFD) != -1;
		return held;
	};
	const int first = insert();
	CHECK(insert() == first);
}

TEST_CASE("disk snapshot: a copy that cannot be written is an error, not a short disk")
{
	TempImage img;
	// a whole number of reads: the last one is empty, so a failed write is not
	// found again by the flush after the loop
	std::ofstream(img.path, std::ios::binary) << std::string(3 * 64 * 1024, 'x');
	rlimit old{};
	REQUIRE(getrlimit(RLIMIT_FSIZE, &old) == 0);
	const auto before = std::signal(SIGXFSZ, SIG_IGN);
	rlimit small = old;
	small.rlim_cur = 100'000;
	REQUIRE(setrlimit(RLIMIT_FSIZE, &small) == 0);
	DiskSnapshots snaps;
	std::string err;
	FILE *f = snaps.open(img.path.string(), &err);
	setrlimit(RLIMIT_FSIZE, &old);
	std::signal(SIGXFSZ, before);
	CHECK(f == nullptr);
	CHECK(err == std::string("cannot copy image: ") + std::strerror(EFBIG));
}
#endif

#ifndef _WIN32
TEST_CASE("disk snapshot: an image that cannot be read is an error, not an empty disk")
{
	DiskSnapshots snaps;
	std::string err;
	// a directory opens for reading and then fails at the first read
	CHECK(snaps.open(fs::temp_directory_path().string(), &err) == nullptr);
	CHECK(err.find("cannot copy image") == 0);
}
#endif

TEST_CASE("disk snapshot: two streams on one image read and write one copy")
{
	// the same image inserted twice.  They share the file offset too, so each
	// access seeks first, as every one in disk_io.cpp does.
	TempImage img;
	std::string err;
	DiskSnapshots snaps;
	FILE *f = snaps.open(img.path.string(), &err);
	REQUIRE(f != nullptr);
	CHECK(ftell(f) == 0);
	FILE *g = snaps.open(img.path.string(), &err);
	REQUIRE(g != nullptr);

	char buf[2];
	REQUIRE(fseek(f, 0, SEEK_SET) == 0);
	REQUIRE(fread(buf, 1, 2, f) == 2); // reads the first two
	REQUIRE(fseek(g, 2, SEEK_SET) == 0);
	REQUIRE(fwrite("zz", 1, 2, g) == 2);
	REQUIRE(fflush(g) == 0);
	REQUIRE(fseek(f, 2, SEEK_SET) == 0);
	REQUIRE(fread(buf, 1, 2, f) == 2);
	CHECK(std::string(buf, 2) == "zz");
	fclose(f);
	fclose(g);
}
