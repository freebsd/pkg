/* SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2014, Vsevolod Stakhov <vsevolod@FreeBSD.org>
 * Copyright (c) 2014, Google Inc.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *       * Redistributions of source code must retain the above copyright
 *         notice, this list of conditions and the following disclaimer.
 *       * Redistributions in binary form must reproduce the above copyright
 *         notice, this list of conditions and the following disclaimer in the
 *         documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED ''AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL AUTHOR BE LIABLE FOR ANY
 * DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 * ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <assert.h>

#include <sys/stat.h>

#include <fcntl.h>
#include <errno.h>
#include "pkg.h"
#include "private/pkg.h"
#include "private/event.h"
#define WITH_STDLIB
#include "libecc/hash/hash_algs.h"
#undef WITH_STDLIB
#include "blake2.h"

/* Separate checksum parts */
#define PKG_CKSUM_SEPARATOR '$'

/* Hash is in format <version>:<typeid>:<hexhash> */
#define PKG_CHECKSUM_SHA256_LEN (SHA256_DIGEST_SIZE * 2 + 1)
#define PKG_CHECKSUM_SHA512_LEN (SHA512_DIGEST_SIZE * 2 + 1)
#define PKG_CHECKSUM_BLAKE2_LEN (BLAKE2B_OUTBYTES * 8 / 5 + sizeof("100") * 2 + 2)
#define PKG_CHECKSUM_BLAKE2S_LEN (BLAKE2S_OUTBYTES * 8 / 5 + sizeof("100") * 2 + 2)
#define PKG_CHECKSUM_BLAKE2_HEX_LEN (BLAKE2B_OUTBYTES * 2 + 1)
#define PKG_CHECKSUM_BLAKE2S_HEX_LEN (BLAKE2S_OUTBYTES * 2 + 1)
#define PKG_CHECKSUM_CUR_VERSION 2

/*
 * pkg_checksum_generate() stores the encoded digest behind a
 * "<version>$<type>$" prefix, which the sizes above do not account for.
 * sizeof() includes the terminating NUL.
 */
#define PKG_CHECKSUM_PREFIX_LEN sizeof("2$100$")

struct kv {
	const char *key;
	const char *value;
};
typedef vec_t(struct kv) kvv_t;

typedef void (*pkg_checksum_hash_func)(kvv_t *entries,
				unsigned char **out, size_t *outlen);
typedef void (*pkg_checksum_hash_bulk_func)(const unsigned char *in, size_t inlen,
				unsigned char **out, size_t *outlen);
typedef void (*pkg_checksum_encode_func)(unsigned char *in, size_t inlen,
				char *out, size_t outlen);

typedef void (*pkg_checksum_hash_file_func)(int fd, unsigned char **out,
    size_t *outlen);

static void pkg_checksum_hash_sha256(kvv_t *entries,
				unsigned char **out, size_t *outlen);
static void pkg_checksum_hash_sha256_bulk(const unsigned char *in, size_t inlen,
				unsigned char **out, size_t *outlen);
static void pkg_checksum_hash_sha256_file(int fd, unsigned char **out,
    size_t *outlen);
static void pkg_checksum_hash_sha512(kvv_t *entries,
				unsigned char **out, size_t *outlen);
static void pkg_checksum_hash_sha512_bulk(const unsigned char *in, size_t inlen,
				unsigned char **out, size_t *outlen);
static void pkg_checksum_hash_sha512_file(int fd, unsigned char **out,
    size_t *outlen);
static void pkg_checksum_hash_blake2(kvv_t *entries,
				unsigned char **out, size_t *outlen);
static void pkg_checksum_hash_blake2_bulk(const unsigned char *in, size_t inlen,
				unsigned char **out, size_t *outlen);
static void pkg_checksum_hash_blake2_file(int fd, unsigned char **out,
    size_t *outlen);
static void pkg_checksum_hash_blake2s(kvv_t *entries,
				unsigned char **out, size_t *outlen);
static void pkg_checksum_hash_blake2s_bulk(const unsigned char *in, size_t inlen,
				unsigned char **out, size_t *outlen);
static void pkg_checksum_hash_blake2s_file(int fd, unsigned char **out,
    size_t *outlen);
static void pkg_checksum_encode_base32(unsigned char *in, size_t inlen,
				char *out, size_t outlen);
static void pkg_checksum_encode_base32_legacy(unsigned char *in, size_t inlen,
				char *out, size_t outlen);
static void pkg_checksum_encode_hex(unsigned char *in, size_t inlen,
				char *out, size_t outlen);

static const struct _pkg_cksum_type {
	const char *name;
	size_t hlen;
	pkg_checksum_hash_func hfunc;
	pkg_checksum_hash_bulk_func hbulkfunc;
	pkg_checksum_hash_file_func hfilefunc;
	pkg_checksum_encode_func encfunc;
} checksum_types[] = {
	[PKG_HASH_TYPE_SHA256_BASE32] = {
		"sha256_base32",
		PKG_CHECKSUM_SHA256_LEN,
		pkg_checksum_hash_sha256,
		pkg_checksum_hash_sha256_bulk,
		pkg_checksum_hash_sha256_file,
		pkg_checksum_encode_base32_legacy
	},
	[PKG_HASH_TYPE_SHA256_HEX] = {
		"sha256_hex",
		PKG_CHECKSUM_SHA256_LEN,
		pkg_checksum_hash_sha256,
		pkg_checksum_hash_sha256_bulk,
		pkg_checksum_hash_sha256_file,
		pkg_checksum_encode_hex
	},
	[PKG_HASH_TYPE_BLAKE2_BASE32] = {
		"blake2_base32",
		PKG_CHECKSUM_BLAKE2_LEN,
		pkg_checksum_hash_blake2,
		pkg_checksum_hash_blake2_bulk,
		pkg_checksum_hash_blake2_file,
		pkg_checksum_encode_base32_legacy
	},
	[PKG_HASH_TYPE_SHA256_RAW] = {
		"sha256_raw",
		SHA256_DIGEST_SIZE,
		pkg_checksum_hash_sha256,
		pkg_checksum_hash_sha256_bulk,
		pkg_checksum_hash_sha256_file,
		NULL
	},
	[PKG_HASH_TYPE_BLAKE2_RAW] = {
		"blake2_raw",
		BLAKE2B_OUTBYTES,
		pkg_checksum_hash_blake2,
		pkg_checksum_hash_blake2_bulk,
		pkg_checksum_hash_blake2_file,
		NULL
	},
	[PKG_HASH_TYPE_BLAKE2S_BASE32] = {
		"blake2s_base32",
		PKG_CHECKSUM_BLAKE2S_LEN,
		pkg_checksum_hash_blake2s,
		pkg_checksum_hash_blake2s_bulk,
		pkg_checksum_hash_blake2s_file,
		pkg_checksum_encode_base32_legacy
	},
	[PKG_HASH_TYPE_BLAKE2S_RAW] = {
		"blake2s_raw",
		BLAKE2S_OUTBYTES,
		pkg_checksum_hash_blake2s,
		pkg_checksum_hash_blake2s_bulk,
		pkg_checksum_hash_blake2s_file,
		NULL
	},
	[PKG_HASH_TYPE_SHA512_BASE32] = {
		"sha512_base32",
		PKG_CHECKSUM_SHA512_LEN,
		pkg_checksum_hash_sha512,
		pkg_checksum_hash_sha512_bulk,
		pkg_checksum_hash_sha512_file,
		pkg_checksum_encode_base32_legacy
	},
	[PKG_HASH_TYPE_SHA512_HEX] = {
		"sha512_hex",
		PKG_CHECKSUM_SHA512_LEN,
		pkg_checksum_hash_sha512,
		pkg_checksum_hash_sha512_bulk,
		pkg_checksum_hash_sha512_file,
		pkg_checksum_encode_hex
	},
	[PKG_HASH_TYPE_SHA512_RAW] = {
		"sha512_raw",
		SHA512_DIGEST_SIZE,
		pkg_checksum_hash_sha512,
		pkg_checksum_hash_sha512_bulk,
		pkg_checksum_hash_sha512_file,
		NULL
	},
	[PKG_HASH_TYPE_BLAKE2_HEX] = {
		"blake2_hex",
		PKG_CHECKSUM_BLAKE2_HEX_LEN,
		pkg_checksum_hash_blake2,
		pkg_checksum_hash_blake2_bulk,
		pkg_checksum_hash_blake2_file,
		pkg_checksum_encode_hex
	},
	[PKG_HASH_TYPE_BLAKE2S_HEX] = {
		"blake2s_hex",
		PKG_CHECKSUM_BLAKE2S_HEX_LEN,
		pkg_checksum_hash_blake2s,
		pkg_checksum_hash_blake2s_bulk,
		pkg_checksum_hash_blake2s_file,
		pkg_checksum_encode_hex
	},
	[PKG_HASH_TYPE_SHA256_ZBASE32] = {
		"sha256_zbase32",
		PKG_CHECKSUM_SHA256_LEN,
		pkg_checksum_hash_sha256,
		pkg_checksum_hash_sha256_bulk,
		pkg_checksum_hash_sha256_file,
		pkg_checksum_encode_base32
	},
	[PKG_HASH_TYPE_BLAKE2_ZBASE32] = {
		"blake2_zbase32",
		PKG_CHECKSUM_BLAKE2_LEN,
		pkg_checksum_hash_blake2,
		pkg_checksum_hash_blake2_bulk,
		pkg_checksum_hash_blake2_file,
		pkg_checksum_encode_base32
	},
	[PKG_HASH_TYPE_BLAKE2S_ZBASE32] = {
		"blake2s_zbase32",
		PKG_CHECKSUM_BLAKE2S_LEN,
		pkg_checksum_hash_blake2s,
		pkg_checksum_hash_blake2s_bulk,
		pkg_checksum_hash_blake2s_file,
		pkg_checksum_encode_base32
	},
	[PKG_HASH_TYPE_UNKNOWN] = {
		NULL,
		-1,
		NULL,
		NULL,
		NULL,
		NULL
	}
};

static int
pkg_checksum_entry_cmp(const void *a, const void *b)
{
	const struct kv *e1 = a;
	const struct kv *e2 = b;
	int r;

	/* Compare field names first. */
	r = strcmp(e1->key, e2->key);
	if (r != 0)
		return r;

	/* If field names are the same, compare values. */
	return (strcmp(e1->value, e2->value));
}

/*
 * At the moment we use the following fields to calculate the unique checksum
 * of the following fields:
 * - name
 * - origin
 * - version
 * - arch
 * - vital flag
 * - options
 * - required_shlibs
 * - provided_shlibs
 * - users
 * - groups
 * - dependencies
 */

int
pkg_checksum_generate(struct pkg *pkg, char *dest, size_t destlen,
       pkg_checksum_type_t type, bool inc_scripts, bool inc_version, bool inc_files __unused)
{
	unsigned char *bdigest;
	char *olduid;
	size_t blen;
	kvv_t entries = vec_init();
	charv_t tofree = vec_init();
	struct pkg_dep *dep = NULL;
	struct pkg_file *f = NULL;
	bool is_group = false;
	int ret = EPKG_FATAL;

	if (pkg == NULL || type >= PKG_HASH_TYPE_UNKNOWN ||
					destlen < checksum_types[type].hlen)
		return (EPKG_FATAL);
	if (pkg_type(pkg) == PKG_GROUP_REMOTE || pkg_type(pkg) == PKG_GROUP_INSTALLED)
		is_group = true;

	vec_push(&entries, ((struct kv){ "name", pkg->name }));
	if (!is_group)
		vec_push(&entries, ((struct kv){ "origin", pkg->origin }));
	if (inc_version && !is_group)
		vec_push(&entries, ((struct kv){ "version", pkg->version }));
	if (!is_group)
		vec_push(&entries, ((struct kv){ "arch", pkg->altabi }));

	vec_push(&entries, ((struct kv){ "vital", pkg->vital ? "1" : "0" }));

	vec_foreach(pkg->options, oi) {
		vec_push(&entries, ((struct kv){ pkg->options.d[oi]->key,
		    pkg->options.d[oi]->value }));
	}

	vec_foreach(pkg->shlibs_required, i) {
		vec_push(&entries, ((struct kv){ "required_shlib", pkg->shlibs_required.d[i] }));
	}

	vec_foreach(pkg->shlibs_provided, i) {
		vec_push(&entries, ((struct kv){ "provided_shlib", pkg->shlibs_provided.d[i] }));
	}

	vec_foreach(pkg->users, i) {
		vec_push(&entries, ((struct kv){ "user", pkg->users.d[i] }));
	}

	vec_foreach(pkg->groups, i) {
		vec_push(&entries, ((struct kv){ "group", pkg->groups.d[i] }));
	}

	while (pkg_deps(pkg, &dep) == EPKG_OK) {
		if (is_group) {
			vec_push(&entries, ((struct kv){ "depend", dep->name }));
		} else {
			xasprintf(&olduid, "%s~%s", dep->name, dep->origin);
			vec_push(&entries, ((struct kv){ "depend", olduid }));
			vec_push(&tofree, olduid);
		}
	}

	vec_foreach(pkg->provides, i) {
		vec_push(&entries, ((struct kv){ "provide", pkg->provides.d[i] }));
	}

	vec_foreach(pkg->requires, i) {
		vec_push(&entries, ((struct kv){ "require", pkg->requires.d[i] }));
	}

	if (inc_scripts) {
		for (int i = 0; i < PKG_SCRIPT_UNKNOWN; i++) {
			if (pkg->scripts[i].shell.len != 0) {
				vec_push(&entries, ((struct kv){ "script", sb_str(&pkg->scripts[i].shell) }));
			}
		}
		for (int i = 0; i < PKG_LUA_UNKNOWN; i++) {
			vec_foreach(pkg->scripts[i].lua, j)
				vec_push(&entries, ((struct kv){ "lua_script", pkg->scripts[i].lua.d[j] }));
		}
	}

	while (pkg_files(pkg, &f) == EPKG_OK) {
		vec_push(&entries, ((struct kv){ f->path, f->sum != NULL ? f->sum : "" }));
	}

	/*
	 * A package missing a field, e.g. from a malformed catalogue, has
	 * nothing to hash for it.
	 */
	size_t n = 0;
	vec_foreach(entries, i) {
		if (entries.d[i].value != NULL)
			entries.d[n++] = entries.d[i];
	}
	entries.len = n;

	/* Sort before hashing */
	qsort(entries.d, entries.len, sizeof(struct kv), pkg_checksum_entry_cmp);

	checksum_types[type].hfunc(&entries, &bdigest, &blen);
	if (blen == 0 || bdigest == NULL)
		goto cleanup;

	if (checksum_types[type].encfunc) {
		size_t i = snprintf(dest, destlen, "%d%c%d%c", PKG_CHECKSUM_CUR_VERSION,
				PKG_CKSUM_SEPARATOR, type, PKG_CKSUM_SEPARATOR);
		assert(i < destlen);
		checksum_types[type].encfunc(bdigest, blen, dest + i, destlen - i);
	}
	else {
		/* For raw formats we just output digest */
		assert(destlen >= blen);
		memcpy(dest, bdigest, blen);
	}

	free(bdigest);
	ret = EPKG_OK;
cleanup:
	vec_free(&entries);
	vec_autofree(&tofree);

	return (ret);
}

bool
pkg_checksum_is_valid(const char *cksum, size_t clen)
{
	const char *sep;
	unsigned int value;

	if (clen < 4)
		return (false);

	sep = strchr(cksum, PKG_CKSUM_SEPARATOR);
	if (sep == NULL || *sep == '\0')
		return (false);

	/* Test version */
	value = strtoul(cksum, NULL, 10);
	if (value != PKG_CHECKSUM_CUR_VERSION)
		return (false);

	cksum = sep + 1;
	sep = strchr(cksum, PKG_CKSUM_SEPARATOR);
	if (sep == NULL || *sep == '\0')
		return (false);

	/* Test type */
	value = strtoul(cksum, NULL, 10);
	if (value >= PKG_HASH_TYPE_UNKNOWN)
		return (false);

	return (true);
}

/* <hashtype>$<hash> */
pkg_checksum_type_t
pkg_checksum_file_get_type(const char *cksum, size_t clen __unused)
{
	unsigned int value;

	if (cksum == NULL || strchr(cksum, PKG_CKSUM_SEPARATOR) == NULL)
		return (PKG_HASH_TYPE_UNKNOWN);

	value = strtoul(cksum, NULL, 10);
	if (value < PKG_HASH_TYPE_UNKNOWN)
		return (value);

	return (PKG_HASH_TYPE_UNKNOWN);
}

/* <version>$<hashtype>$<hash> */
pkg_checksum_type_t
pkg_checksum_get_type(const char *cksum, size_t clen __unused)
{
	const char *sep;
	unsigned int value;

	sep = strchr(cksum, PKG_CKSUM_SEPARATOR);
	if (sep != NULL && *sep != '\0') {
		value = strtoul(sep + 1, NULL, 10);
		if (value < PKG_HASH_TYPE_UNKNOWN)
			return (value);
	}

	return (PKG_HASH_TYPE_UNKNOWN);
}

static void
pkg_checksum_hash_sha256(kvv_t *entries,
		unsigned char **out, size_t *outlen)
{
	sha256_context sign_ctx;

	sha256_init(&sign_ctx);

	vec_foreach(*entries, i) {
		sha256_update(&sign_ctx, entries->d[i].key, strlen(entries->d[i].key));
		sha256_update(&sign_ctx, entries->d[i].value, strlen(entries->d[i].value));
	}
	*out = xmalloc(SHA256_DIGEST_SIZE);
	sha256_final(&sign_ctx, *out);
	*outlen = SHA256_DIGEST_SIZE;
}

static void
pkg_checksum_hash_sha256_bulk(const unsigned char *in, size_t inlen,
				unsigned char **out, size_t *outlen)
{
	sha256_context sign_ctx;

	*out = xmalloc(SHA256_DIGEST_SIZE);
	sha256_init(&sign_ctx);
	sha256_update(&sign_ctx, in, inlen);
	sha256_final(&sign_ctx, *out);
	*outlen = SHA256_DIGEST_SIZE;
}

static void
pkg_checksum_hash_sha256_file(int fd, unsigned char **out, size_t *outlen)
{
	char buffer[8192];
	ssize_t r;

	sha256_context sign_ctx;
	*out = xmalloc(SHA256_DIGEST_SIZE);
	sha256_init(&sign_ctx);
	while ((r = read(fd, buffer, sizeof(buffer))) > 0)
		sha256_update(&sign_ctx, buffer, r);
	if (r < 0) {
		free(*out);
		*out = NULL;
		*outlen = 0;
		return;
	}
	sha256_final(&sign_ctx, *out);
	*outlen = SHA256_DIGEST_SIZE;
}

static void
pkg_checksum_hash_sha512(kvv_t *entries,
		unsigned char **out, size_t *outlen)
{
	sha512_context sign_ctx;

	sha512_init(&sign_ctx);

	vec_foreach(*entries, i) {
		sha512_update(&sign_ctx, entries->d[i].key, strlen(entries->d[i].key));
		sha512_update(&sign_ctx, entries->d[i].value, strlen(entries->d[i].value));
	}
	*out = xmalloc(SHA512_DIGEST_SIZE);
	sha512_final(&sign_ctx, *out);
	*outlen = SHA512_DIGEST_SIZE;
}

static void
pkg_checksum_hash_sha512_bulk(const unsigned char *in, size_t inlen,
				unsigned char **out, size_t *outlen)
{
	sha512_context sign_ctx;

	*out = xmalloc(SHA512_DIGEST_SIZE);
	sha512_init(&sign_ctx);
	sha512_update(&sign_ctx, in, inlen);
	sha512_final(&sign_ctx, *out);
	*outlen = SHA512_DIGEST_SIZE;
}

static void
pkg_checksum_hash_sha512_file(int fd, unsigned char **out, size_t *outlen)
{
	char buffer[8192];
	ssize_t r;

	sha512_context sign_ctx;
	*out = xmalloc(SHA512_DIGEST_SIZE);
	sha512_init(&sign_ctx);
	while ((r = read(fd, buffer, sizeof(buffer))) > 0)
		sha512_update(&sign_ctx, buffer, r);
	if (r < 0) {
		free(*out);
		*out = NULL;
		*outlen = 0;
		return;
	}
	sha512_final(&sign_ctx, *out);
	*outlen = SHA512_DIGEST_SIZE;
}

static void
pkg_checksum_hash_blake2(kvv_t *entries,
		unsigned char **out, size_t *outlen)
{
	blake2b_state st;

	blake2b_init (&st, BLAKE2B_OUTBYTES);

	vec_foreach(*entries, i) {
		blake2b_update (&st, entries->d[i].key, strlen(entries->d[i].key));
		blake2b_update (&st, entries->d[i].value, strlen(entries->d[i].value));
	}
	*out = xmalloc(BLAKE2B_OUTBYTES);
	blake2b_final (&st, *out, BLAKE2B_OUTBYTES);
	*outlen = BLAKE2B_OUTBYTES;
}

static void
pkg_checksum_hash_blake2_bulk(const unsigned char *in, size_t inlen,
				unsigned char **out, size_t *outlen)
{
	*out = xmalloc(BLAKE2B_OUTBYTES);
	blake2b(*out, BLAKE2B_OUTBYTES,  in, inlen, NULL, 0);
	*outlen = BLAKE2B_OUTBYTES;
}

static void
pkg_checksum_hash_blake2_file(int fd, unsigned char **out, size_t *outlen)
{
	char buffer[8192];
	ssize_t r;

	blake2b_state st;
	blake2b_init(&st, BLAKE2B_OUTBYTES);

	while ((r = read(fd, buffer, sizeof(buffer))) > 0)
		blake2b_update(&st, buffer, r);
	if (r < 0) {
		*out = NULL;
		*outlen = 0;
		return;
	}
	*out = xmalloc(BLAKE2B_OUTBYTES);
	blake2b_final(&st, *out, BLAKE2B_OUTBYTES);
	*outlen = BLAKE2B_OUTBYTES;
}

static void
pkg_checksum_hash_blake2s(kvv_t *entries,
		unsigned char **out, size_t *outlen)
{
	blake2s_state st;

	blake2s_init (&st, BLAKE2S_OUTBYTES);

	vec_foreach(*entries, i) {
		blake2s_update (&st, entries->d[i].key, strlen(entries->d[i].key));
		blake2s_update (&st, entries->d[i].value, strlen(entries->d[i].value));
	}
	*out = xmalloc(BLAKE2S_OUTBYTES);
	blake2s_final (&st, *out, BLAKE2S_OUTBYTES);
	*outlen = BLAKE2S_OUTBYTES;
}

static void
pkg_checksum_hash_blake2s_bulk(const unsigned char *in, size_t inlen,
				unsigned char **out, size_t *outlen)
{
	*out = xmalloc(BLAKE2S_OUTBYTES);
	blake2s(*out, BLAKE2S_OUTBYTES,  in, inlen, NULL, 0);
	*outlen = BLAKE2S_OUTBYTES;
}

static void
pkg_checksum_hash_blake2s_file(int fd, unsigned char **out, size_t *outlen)
{
	char buffer[8192];
	ssize_t r;

	blake2s_state st;
	blake2s_init(&st, BLAKE2S_OUTBYTES);

	while ((r = read(fd, buffer, sizeof(buffer))) > 0)
		blake2s_update(&st, buffer, r);
	if (r < 0) {
		*out = NULL;
		*outlen = 0;
		return;
	}
	*out = xmalloc(BLAKE2S_OUTBYTES);
	blake2s_final(&st, *out, BLAKE2S_OUTBYTES);
	*outlen = BLAKE2S_OUTBYTES;
}

/*
 * z-base-32 alphabet, see:
 * http://philzimmermann.com/docs/human-oriented-base-32-encoding.txt
 */
static const char b32[]="ybndrfg8ejkmcpqxot1uwisza345h769";

/*
 * Standard z-base-32 encoding: the input bit stream is consumed most
 * significant bit first and every group of 5 bits is mapped through the
 * alphabet above.
 */
static void
pkg_checksum_encode_base32(unsigned char *in, size_t inlen,
				char *out, size_t outlen)
{
	size_t i, r = 0;
	unsigned int acc = 0;
	int nbits = 0;

	if (outlen < (inlen * 8 + 4) / 5 + 1) {
		pkg_emit_error("cannot encode base32 as outlen is not sufficient");
		return;
	}

	for (i = 0; i < inlen; i++) {
		acc = (acc << 8) | in[i];
		nbits += 8;
		while (nbits >= 5) {
			nbits -= 5;
			out[r++] = b32[(acc >> nbits) & 0x1F];
		}
	}
	if (nbits > 0)
		out[r++] = b32[(acc << (5 - nbits)) & 0x1F];

	out[r] = 0;
}

/*
 * Historical implementation kept for compatibility with the checksums it
 * already produced: it consumes the input bits least significant bit
 * first, which does not match the z-base-32 specification.  Checksums
 * stored with the *_BASE32 types must keep using it.
 */
static void
pkg_checksum_encode_base32_legacy(unsigned char *in, size_t inlen,
				char *out, size_t outlen)
{
	size_t i;
	int remain = -1, r, x;

	if (outlen < inlen * 8 / 5) {
		pkg_emit_error("cannot encode base32 as outlen is not sufficient");
		return;
	}

	for (i = 0, r = 0; i < inlen; i++) {
		switch (i % 5) {
		case 0:
			/* 8 bits of input and 3 to remain */
			x = in[i];
			remain = in[i] >> 5;
			out[r++] = b32[x & 0x1F];
			break;
		case 1:
			/* 11 bits of input, 1 to remain */
			x = remain | in[i] << 3;
			out[r++] = b32[x & 0x1F];
			out[r++] = b32[x >> 5 & 0x1F];
			remain = x >> 10;
			break;
		case 2:
			/* 9 bits of input, 4 to remain */
			x = remain | in[i] << 1;
			out[r++] = b32[x & 0x1F];
			remain = x >> 5;
			break;
		case 3:
			/* 12 bits of input, 2 to remain */
			x = remain | in[i] << 4;
			out[r++] = b32[x & 0x1F];
			out[r++] = b32[x >> 5 & 0x1F];
			remain = x >> 10 & 0x3;
			break;
		case 4:
			/* 10 bits of output, nothing to remain */
			x = remain | in[i] << 2;
			out[r++] = b32[x & 0x1F];
			out[r++] = b32[x >> 5 & 0x1F];
			remain = -1;
			break;
		default:
			/* Not to be happen */
			break;
		}

	}
	if (remain >= 0)
		out[r++] = b32[remain];

	out[r] = 0;
}

static void
pkg_checksum_encode_hex(unsigned char *in, size_t inlen,
				char *out, size_t outlen)
{
	size_t i;
	static const char hex[] = "0123456789abcdef";

	if (outlen < inlen * 2) {
		pkg_emit_error("cannot encode hex as outlen is not sufficient");
		return;
	}

	for (i = 0; i < inlen; i++) {
		out[i * 2] = hex[in[i] >> 4];
		out[i * 2 + 1] = hex[in[i] & 0xf];
	}

	out[inlen * 2] = '\0';
}

pkg_checksum_type_t
pkg_checksum_type_from_string(const char *name)
{
	int i;
	for (i = 0; i < PKG_HASH_TYPE_UNKNOWN; i ++) {
		if (STRIEQ(name, checksum_types[i].name))
			return (i);
	}

	return (PKG_HASH_TYPE_UNKNOWN);
}

const char*
pkg_checksum_type_to_string(pkg_checksum_type_t type)
{
	return (checksum_types[type].name);
}

size_t
pkg_checksum_type_size(pkg_checksum_type_t type)
{
	return (checksum_types[type].hlen);
}

/*
 * Size of the buffer pkg_checksum_generate() needs: the encoded digest
 * and the prefix it writes in front of it.
 */
size_t
pkg_checksum_string_size(pkg_checksum_type_t type)
{
	return (pkg_checksum_type_size(type) + PKG_CHECKSUM_PREFIX_LEN);
}

int
pkg_checksum_calculate(struct pkg *pkg, struct pkgdb *db, bool inc_scripts,
    bool inc_version, bool inc_files)
{
	char *new_digest;
	struct pkg_repo *repo;
	int rc = EPKG_OK;
	pkg_checksum_type_t type;

	if (sizeof(void *) == 8)
		type = PKG_HASH_TYPE_BLAKE2_BASE32;
	else
		type = PKG_HASH_TYPE_BLAKE2S_BASE32;

	if (pkg->reponame != NULL) {
		repo = pkg_repo_find(pkg->reponame);

		if (repo != NULL)
			type = repo->meta->digest_format;
	}

	new_digest = xmalloc(pkg_checksum_string_size(type));
	if (pkg_checksum_generate(pkg, new_digest, pkg_checksum_string_size(type),
	    type, inc_scripts, inc_version, inc_files)
			!= EPKG_OK) {
		free(new_digest);
		return (EPKG_FATAL);
	}

	free(pkg->digest);
	pkg->digest = new_digest;

	if (db != NULL)
		pkgdb_set_pkg_digest(db, pkg);

	return (rc);
}


unsigned char *
pkg_checksum_data(const unsigned char *in, size_t inlen,
	pkg_checksum_type_t type)
{
	const struct _pkg_cksum_type *cksum;
	unsigned char *out, *res = NULL;
	size_t outlen;

	if (type >= PKG_HASH_TYPE_UNKNOWN || in == NULL)
		return (NULL);

	/* Zero terminated string */
	if (inlen == 0) {
		inlen = strlen(in);
	}

	cksum = &checksum_types[type];

	cksum->hbulkfunc(in, inlen, &out, &outlen);
	if (out != NULL) {
		if (cksum->encfunc != NULL) {
			res = xmalloc(cksum->hlen);
			cksum->encfunc(out, outlen, res, cksum->hlen);
			free(out);
		}
		else {
			res = out;
		}
	}

	return (res);
}

unsigned char *
pkg_checksum_fileat(int rootfd, const char *path, pkg_checksum_type_t type)
{
	int fd, e;
	unsigned char *ret;

	if ((fd = openat(rootfd, path, O_RDONLY | O_CLOEXEC)) == -1) {
		pkg_emit_error("Unable to open %s: %s", path,
		    strerror(errno));
		return (NULL);
	}

	ret = pkg_checksum_fd(fd, type);
	e = errno;

	close(fd);

	if (ret == NULL) {
		pkg_emit_error("Unable to compute the checksum of %s: %s",
		    path, strerror(e));
	}

	return (ret);
}

unsigned char *
pkg_checksum_file(const char *path, pkg_checksum_type_t type)
{
	return pkg_checksum_fileat(AT_FDCWD, path, type);
}

unsigned char *
pkg_checksum_fd(int fd, pkg_checksum_type_t type)
{
	const struct _pkg_cksum_type *cksum;
	unsigned char *out = NULL, *res = NULL;
	size_t outlen = 0;

	if (type >= PKG_HASH_TYPE_UNKNOWN || fd < 0)
		return (NULL);

	cksum = &checksum_types[type];
	cksum->hfilefunc(fd, &out, &outlen);
	if (out != NULL) {
		if (cksum->encfunc != NULL) {
			res = xmalloc(cksum->hlen);
			cksum->encfunc(out, outlen, res, cksum->hlen);
			free(out);
		} else {
			res = out;
		}
	}

	return (res);
}

static unsigned char *
pkg_checksum_symlink_readlink(const char *linkbuf, int linklen,
    pkg_checksum_type_t type)
{
	const char *lnk;

	lnk = linkbuf;

	/*
	 * It is known that \0 is added to the checksum in case the symlink
	 * targets an absolute path but the behaviour is kept for compat
	 */
	return (pkg_checksum_data(RELATIVE_PATH(lnk), linklen, type));
}

unsigned char *
pkg_checksum_symlink(const char *path, pkg_checksum_type_t type)
{
	return pkg_checksum_symlinkat(AT_FDCWD, path, type);
}

unsigned char *
pkg_checksum_symlinkat(int fd, const char *path, pkg_checksum_type_t type)
{
	char linkbuf[MAXPATHLEN];
	int linklen;

	if ((linklen = readlinkat(fd, path, linkbuf, sizeof(linkbuf) - 1)) == -1) {
		pkg_emit_errno("pkg_checksum_symlinkat", "readlink failed");
		return (NULL);
	}
	linkbuf[linklen] = '\0';

	return (pkg_checksum_symlink_readlink(linkbuf, linklen, type));
}

int
pkg_checksum_validate_file(const char *path, const char *sum)
{
	return pkg_checksum_validate_fileat(AT_FDCWD, path, sum);
}

static int
pkg_checksum_validate_at(int rootfd, const char *path, const char *sum,
    int flag)
{
	struct stat st;
	char *newsum;
	pkg_checksum_type_t type;

	type = pkg_checksum_file_get_type(sum, strlen(sum));
	if (type == PKG_HASH_TYPE_UNKNOWN) {
		type = PKG_HASH_TYPE_SHA256_HEX;
	} else {
		sum = strchr(sum, PKG_CKSUM_SEPARATOR);
		if (sum != NULL)
			sum++;
	}

	if (fstatat(rootfd, path, &st, flag) == -1) {
		return (errno);
	}

	if (S_ISLNK(st.st_mode))
		newsum = pkg_checksum_symlinkat(rootfd, path, type);
	else
		newsum = pkg_checksum_fileat(rootfd, path, type);

	if (newsum == NULL)
		return (-1);

	if (!STREQ(sum, newsum)) {
		free(newsum);
		return (-1);
	}

	free(newsum);

	return (0);
}

/* The files of a package record a symlink by the name it points to */
int
pkg_checksum_validate_fileat(int rootfd, const char *path, const char *sum)
{
	return (pkg_checksum_validate_at(rootfd, path, sum, AT_SYMLINK_NOFOLLOW));
}

/* A package whose file is a symlink is the package it points to. */
int
pkg_checksum_validate_package(const char *path, const char *sum)
{
	return (pkg_checksum_validate_at(AT_FDCWD, path, sum, 0));
}

char *
pkg_checksum_generate_file(const char *path, pkg_checksum_type_t type)
{
	return pkg_checksum_generate_fileat(AT_FDCWD, path, type);
}

static char *
pkg_checksum_generate_at(int rootfd, const char *path,
    pkg_checksum_type_t type, int flag)
{
	struct stat st;
	unsigned char *sum;
	char *cksum;

	if (fstatat(rootfd, path, &st, flag) == -1) {
		pkg_emit_errno("pkg_checksum_generate_file", "lstat");
		return (NULL);
	}

	if (S_ISLNK(st.st_mode))
		sum = pkg_checksum_symlinkat(rootfd, path, type);
	else
		sum = pkg_checksum_fileat(rootfd, path, type);

	if (sum == NULL)
		return (NULL);

	xasprintf(&cksum, "%d%c%s", type, PKG_CKSUM_SEPARATOR, sum);
	free(sum);

	return (cksum);
}

/* The files of a package record a symlink by the name it points to */
char *
pkg_checksum_generate_fileat(int rootfd, const char *path,
    pkg_checksum_type_t type)
{
	return (pkg_checksum_generate_at(rootfd, path, type, AT_SYMLINK_NOFOLLOW));
}

/* A package whose file is a symlink is the package it points to */
char *
pkg_checksum_generate_package(const char *path, pkg_checksum_type_t type)
{
	return (pkg_checksum_generate_at(AT_FDCWD, path, type, 0));
}
