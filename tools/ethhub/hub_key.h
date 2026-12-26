/* SPDX-License-Identifier: GPL-2.0-only
 * Part of maxivmac (GPL v2, see LICENSE).
 *
 * hub_key.h - the key file and the keyed hello, the one copy for both ends:
 * ethhub.c includes it (the hub still builds with one cc command) and so does
 * the emulator's src/devices/eth_hub_auth.cpp, so this is C that also compiles
 * as C++.
 */
#pragma once

#include "hmac_sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define HUB_KEY_MIN 16
#define HUB_KEY_MAX 1024
/* room for the longest key, a CR LF and one byte that shows there is more */
#define HUB_KEY_BUF (HUB_KEY_MAX + 3)
#define HUB_HELLO_LEN 13
#define HUB_HELLO_TAG_LEN 8
#define HUB_HELLO_MAGIC 0xE7

/* What is wrong with the file, or NULL.  The secret is all there is, so (like
 * an ssh key) it must be private to the user who runs this. */
static inline const char *hub_key_file_fault(const struct stat *st, uid_t user)
{
    if (!S_ISREG(st->st_mode))
        return "is not a regular file";
    if (st->st_uid != user)
        return "is owned by another user than the one running this (in a container, run as the "
               "file's owner)";
    if (st->st_mode & 077)
        return "is accessible by group/other (chmod 600)";
    if (st->st_size > HUB_KEY_MAX + 2)
        return "is longer than 1024 bytes";
    return NULL;
}

/* Reads the key into buf[0 .. *len), trailing CR/LF stripped and nothing
 * silently cut off; the rest of buf is zero.  Returns what is wrong, or NULL;
 * on a fault the whole of buf is wiped, and errno is 0 unless a call failed. */
static inline const char *hub_key_load(const char *path, uid_t user, uint8_t buf[HUB_KEY_BUF],
                                       size_t *len)
{
    struct stat st;
    const char *fault = NULL;
    ssize_t n = 0;
    int saved;
    /* non-blocking: a FIFO must not hang the start */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    memset(buf, 0, HUB_KEY_BUF);
    *len = 0;
    if (fd < 0) /* mull-ignore: cxx_lt_to_le, differs only with stdin closed */
        return "cannot be opened";
    errno = 0;
    if (fstat(fd, &st) != 0)
        fault = "cannot be examined";
    else
        fault = hub_key_file_fault(&st, user);
    if (!fault) {
        n = read(fd, buf, HUB_KEY_BUF);
        if (n < 0)
            fault = "cannot be read";
    }
    saved = errno;
    close(fd);
    if (!fault) {
        size_t got = (size_t)n;
        /* Mutant let through: only a sanitizer sees a read before an empty buffer */
        while (got > 0 &&                                   /* mull-ignore: cxx_gt_to_ge */
               (buf[got - 1] == '\n' || buf[got - 1] == '\r')) /* mull-ignore: cxx_gt_to_ge */
            got--;                                          /* mull-ignore: cxx_gt_to_ge */
        if (got > HUB_KEY_MAX)
            fault = "is longer than 1024 bytes";
        else if (got < HUB_KEY_MIN)
            fault = "is shorter than 16 bytes";
        else {
            *len = got;
            secure_zero(buf + got, HUB_KEY_BUF - got); /* the trimmed bytes */
        }
    }
    if (fault)
        secure_zero(buf, HUB_KEY_BUF); /* mull-ignore: cxx_remove_void_call */
    errno = saved;
    return fault;
}

static inline int hub_key_is_one_byte_repeated(const uint8_t *key, size_t len)
{
    return memcmp(key, key + 1, len - 1) == 0;
}

/* The tag of a hello: HMAC over "ethhub-hello-v1" and its first five bytes. */
static inline void hub_hello_tag(const HmacKey *hk, const uint8_t hdr[5],
                                 uint8_t tag[HUB_HELLO_TAG_LEN])
{
    static const char ctx[] = "ethhub-hello-v1";
    uint8_t msg[sizeof ctx - 1 + 5], full[32];
    memcpy(msg, ctx, sizeof ctx - 1);
    memcpy(msg + sizeof ctx - 1, hdr, 5);
    hmac_fast(hk, msg, sizeof msg, full);
    memcpy(tag, full, HUB_HELLO_TAG_LEN);
    secure_zero(full, sizeof full); /* mull-ignore: cxx_remove_void_call */
}

/* The keyed hello for `t`, unix time in seconds. */
static inline void hub_hello_fill(const HmacKey *hk, uint32_t t, uint8_t out[HUB_HELLO_LEN])
{
    out[0] = HUB_HELLO_MAGIC;
    out[1] = (uint8_t)(t >> 24);
    out[2] = (uint8_t)(t >> 16);
    out[3] = (uint8_t)(t >> 8);
    out[4] = (uint8_t)t;
    hub_hello_tag(hk, out, out + 5);
}
