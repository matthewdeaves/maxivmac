/*
	disk_snapshot.cpp — see disk_snapshot.h.
*/
#include "storage/disk_snapshot.h"

#include <cerrno>
#include <cstring>
#include <filesystem>
#ifdef _WIN32
#include <io.h> /* dup, close */
#include <cstdlib>
#include <wchar.h>
#else
#include <unistd.h>
#endif

/* A file of its own that goes away when it is closed */
static FILE *TempCopy()
{
#ifdef _WIN32
	/* the C runtime's tmpfile() may write in the drive's root, which needs an
	   administrator: use the user's temporary folder.  D: delete on close. */
	wchar_t *name = _wtempnam(nullptr, L"mxv");
	FILE *f = name ? _wfopen(name, L"w+bTD") : nullptr;
	free(name);
	return f;
#else
	return tmpfile();
#endif
}

DiskSnapshots::~DiskSnapshots()
{
	for (const auto &kv : copies_) (void)fclose(kv.second);
}

FILE *DiskSnapshots::open(const std::string &path, std::string *err)
{
	auto fail = [&](const char *what) -> FILE * {
		if (err) *err = std::string(what) + ": " + strerror(errno);
		return nullptr;
	};

	// one image, one copy: after a restart the disk is re-inserted by its
	// absolute path, however it was first named
	std::error_code ec;
	std::string key =
		std::filesystem::weakly_canonical(std::filesystem::absolute(path, ec), ec).string();
	// Mutant let through: the fallback for a path the library cannot resolve
	if (ec || key.empty()) key = path; /* mull-ignore: cxx_replace_scalar_call */
	auto it = copies_.find(key);
	if (it == copies_.end())
	{
		FILE *src = fopen(path.c_str(), "rb");
		if (!src) return fail("cannot read image");
		FILE *copy = TempCopy();
		if (!copy)
		{
			const int e = errno;
			(void)fclose(src); // only read from
			errno = e;
			return fail("cannot create temporary file");
		}
		char buf[64 * 1024];
		size_t n;
		bool ok = true; // mull-ignore: cxx_init_const, the loop sets it before it is read
		// a short read is the end of the file, or an error: no read after it
		do
		{
			n = fread(buf, 1, sizeof buf, src);
			ok = fwrite(buf, 1, n, copy) == n;
		} while (ok && n == sizeof buf);
		const bool readErr = ferror(src) != 0;
		(void)fclose(src); // only read from
		if (!ok || readErr || fflush(copy) != 0)
		{
			const int e = errno;
			(void)fclose(copy); // the copy is thrown away
			errno = e;
			return fail("cannot copy image");
		}
		it = copies_.emplace(key, copy).first;
	}

	// cppcheck-suppress derefInvalidIteratorRedundantCheck ; emplace() does not return end()
	const int fd = dup(fileno(it->second));
	if (fd < 0) return fail("dup"); /* mull-ignore: cxx_lt_to_le, differs only with stdin closed */
	FILE *f = fdopen(fd, "rb+");
	if (!f)
	{
		const int e = errno;
		close(fd);
		// Mutant let through: fdopen does not fail on a copy of our own open file
		errno = e; // mull-ignore: cxx_assign_const
		return fail("fdopen");
	}
	// The streams share one file offset and one set of bytes: none may keep
	// its own buffer of either.  And the copy left the offset at its end.
	(void)setvbuf(f, nullptr, _IONBF, 0);
	// Mutant let through: a seek to the start of an open regular file does not fail
	if (fseek(f, 0, SEEK_SET) != 0) // mull-ignore: cxx_ne_to_eq
	{
		(void)fclose(f);
		return fail("fseek");
	}
	return f;
}
