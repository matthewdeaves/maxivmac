/*
	serial_factory — Create serial backends from command-line mode strings.
*/

#include "devices/serial_factory.h"
#include "core/option_parse.h"
#include "devices/serial_loopback.h"
#include "devices/serial_file.h"
#ifndef _WIN32
#include "devices/serial_pty.h"
#endif
#if HAVE_SLIRP
#include "devices/serial_slirp.h"
#endif
#include <cstdio>
#include <cstring>

std::unique_ptr<SerialBackend> CreateSerialBackend(const std::string &mode, int chan)
{
	if (mode.empty()) return nullptr;

	const SerialMode *def = FindSerialMode(mode);
	if (def && !*SerialModeMissing(def->kind)) switch (def->kind)
		{
		case SerialKind::Loopback:
			fprintf(stderr, "[SER] ch%d: loopback backend attached\n", chan);
			return std::make_unique<LoopbackBackend>();
		case SerialKind::File:
		{
			std::string tx, rx, err;
			if (!ParseSerialFileSpec(std::string_view(mode).substr(def->name.size()), tx, rx, err))
			{
				fprintf(stderr, "[SER] ch%d: %s\n", chan, err.c_str());
				return nullptr;
			}
			fprintf(stderr, "[SER] ch%d: file backend", chan);
			if (!tx.empty()) fprintf(stderr, " tx=%s", tx.c_str());
			if (!rx.empty()) fprintf(stderr, " rx=%s", rx.c_str());
			fprintf(stderr, "\n");
			return std::make_unique<FileBackend>(tx, rx);
		}
		case SerialKind::Pty:
#ifndef _WIN32
			return std::make_unique<PtyBackend>(chan);
#else
			break;
#endif
		case SerialKind::Slip:
#if HAVE_SLIRP
			fprintf(stderr, "[SER] ch%d: SLIP/libslirp backend\n", chan);
			return std::make_unique<SlirpBackend>();
#else
			break;
#endif
		}

	fprintf(stderr, "[SER] ch%d: unknown serial mode '%s'\n", chan, mode.c_str());
	return nullptr;
}
