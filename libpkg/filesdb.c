/*-
 * Copyright (c) 2026 Baptiste Daroussin <bapt@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/types.h>
#include <sys/stat.h>

#include <archive.h>
#include <archive_entry.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pkg.h"
#include "private/event.h"
#include "private/pkg.h"
#include "private/filesdb.h"

/* Uncompressed size of a block: a compromise between ratio and lookup cost */
#define FDB_BLOCK_SIZE	(256 * 1024)

#define FDB_HEADER_FMT \
	"PKGFDB1\n" \
	"version %d\n" \
	"nblocks %010u\n" \
	"pkgtable %010lld %010lld\n" \
	"index %010lld\n" \
	"\n"

struct fdb_ent {
	uint32_t dir;
	uint32_t pkg;
	uint32_t off;	/* offset of the basename in the arena */
};
typedef vec_t(struct fdb_ent) fdbentv_t;

struct fdb_block {
	off_t	off;
	size_t	len;
	char	*first;
};
typedef vec_t(struct fdb_block) fdbblockv_t;
typedef vec_t(uint32_t) fdbidv_t;

struct pkg_filesdb {
	int		fd;
	uint32_t	nblocks;
	off_t		pkgtable_off;
	size_t		pkgtable_len;
	off_t		index_off;
	char		**names;
	char		**versions;
	size_t		npkgs;
	fdbblockv_t	blocks;
	charv_t		match_names;
	charv_t		match_versions;
};

/* Compress buf as an independent zstd frame appended to outfd. */
static int
fdb_write_block(int outfd, const char *buf, size_t len, off_t *off,
    size_t *lenout)
{
	struct archive *aw;
	struct archive_entry *ae;
	char clevel_buf[16];
	off_t start;
	int clevel;

	start = lseek(outfd, 0, SEEK_END);
	if (start == -1)
		return (EPKG_FATAL);

	/* An empty block is stored as nothing at all: an empty zstd frame is
	 * not readable as a raw archive. */
	if (len == 0) {
		*off = start;
		*lenout = 0;
		return (EPKG_OK);
	}

	aw = archive_write_new();
	if (aw == NULL)
		return (EPKG_FATAL);
	archive_write_add_filter_zstd(aw);
	archive_write_set_format_raw(aw);
	clevel = pkg_object_int(pkg_config_get("COMPRESSION_LEVEL"));
	if (clevel == -1)
		clevel = 19;
	snprintf(clevel_buf, sizeof(clevel_buf), "%d", clevel);
	archive_write_set_filter_option(aw, NULL, "compression-level",
	    clevel_buf);
	if (archive_write_open_fd(aw, outfd) != ARCHIVE_OK) {
		pkg_emit_error("%s", archive_error_string(aw));
		archive_write_free(aw);
		return (EPKG_FATAL);
	}
	ae = archive_entry_new();
	archive_entry_set_pathname(ae, "files");
	archive_entry_set_size(ae, len);
	archive_entry_set_filetype(ae, AE_IFREG);
	if (archive_write_header(aw, ae) != ARCHIVE_OK ||
	    (len > 0 && archive_write_data(aw, buf, len) < 0)) {
		pkg_emit_error("%s", archive_error_string(aw));
		archive_entry_free(ae);
		archive_write_free(aw);
		return (EPKG_FATAL);
	}
	archive_entry_free(ae);
	if (archive_write_close(aw) != ARCHIVE_OK) {
		pkg_emit_error("%s", archive_error_string(aw));
		archive_write_free(aw);
		return (EPKG_FATAL);
	}
	archive_write_free(aw);

	*off = start;
	*lenout = (size_t)(lseek(outfd, 0, SEEK_END) - start);

	return (EPKG_OK);
}

/* Read and decompress the block at [off, off + len). */
static char *
fdb_read_block(int fd, off_t off, size_t len, size_t *outlen)
{
	struct archive *a;
	struct archive_entry *ae;
	char *comp, *buf = NULL;
	size_t alloc = 0, used = 0;
	ssize_t n;

	if (len == 0) {
		if (outlen != NULL)
			*outlen = 0;
		return (xstrdup(""));
	}
	comp = xmalloc(len);
	if (pread(fd, comp, len, off) != (ssize_t)len) {
		free(comp);
		return (NULL);
	}
	a = archive_read_new();
	if (a == NULL) {
		free(comp);
		return (NULL);
	}
	archive_read_support_filter_all(a);
	archive_read_support_format_raw(a);
	if (archive_read_open_memory(a, comp, len) != ARCHIVE_OK) {
		archive_read_free(a);
		free(comp);
		return (NULL);
	}
	/* A block holding nothing is a valid, empty, block */
	n = archive_read_next_header(a, &ae);
	if (n == ARCHIVE_EOF) {
		archive_read_close(a);
		archive_read_free(a);
		free(comp);
		if (outlen != NULL)
			*outlen = 0;
		return (xstrdup(""));
	}
	if (n != ARCHIVE_OK) {
		archive_read_free(a);
		free(comp);
		return (NULL);
	}
	for (;;) {
		if (used == alloc) {
			alloc = alloc == 0 ? 65536 : alloc * 2;
			buf = xrealloc(buf, alloc);
		}
		n = archive_read_data(a, buf + used, alloc - used);
		if (n < 0) {
			free(buf);
			buf = NULL;
			break;
		}
		if (n == 0)
			break;
		used += (size_t)n;
	}
	if (buf != NULL && used == alloc)
		buf = xrealloc(buf, used + 1);
	if (buf != NULL)
		buf[used] = '\0';
	archive_read_close(a);
	archive_read_free(a);
	free(comp);

	if (outlen != NULL)
		*outlen = used;

	return (buf);
}

static void
fdb_split_pkg(const char *line, char **name, char **version)
{
	const char *sp = strchr(line, ' ');

	if (sp == NULL) {
		*name = xstrdup(line);
		*version = xstrdup("");
		return;
	}
	*name = xstrndup(line, sp - line);
	*version = xstrdup(sp + 1);
}

/* Append s to the arena, returning its offset. */
static uint32_t
fdb_arena_add(sb_t *arena, const char *s)
{
	uint32_t off = (uint32_t)arena->len;

	sb_cat(arena, s);
	sb_cat_c(arena, '\0');

	return (off);
}

static const char *
fdb_arena_get(const sb_t *arena, uint32_t off)
{
	return (arena->d + off);
}

static sb_t *fdb_sort_arena;

static int
fdb_ent_cmp(const void *a, const void *b)
{
	const struct fdb_ent *ea = a, *eb = b;
	int r;

	if (ea->dir != eb->dir)
		return (ea->dir < eb->dir ? -1 : 1);
	r = strcmp(fdb_arena_get(fdb_sort_arena, ea->off),
	    fdb_arena_get(fdb_sort_arena, eb->off));

	return (r);
}

/* Append the package identifiers to the block, patch its header, write it. */
static int
fdb_flush_block(int outfd, sb_t *blk, fdbidv_t *ids,
    fdbblockv_t *blocks)
{
	struct fdb_block *b = &blocks->d[blocks->len - 1];
	char hdr[64];
	size_t i, idoff, count;
	int hlen, ret;

	count = ids->len;
	idoff = blk->len;
	for (i = 0; i < count; i++) {
		uint8_t le[4] = {
			(uint8_t)(ids->d[i] & 0xff),
			(uint8_t)((ids->d[i] >> 8) & 0xff),
			(uint8_t)((ids->d[i] >> 16) & 0xff),
			(uint8_t)((ids->d[i] >> 24) & 0xff),
		};

		sb_cat_n(blk, (const char *)le, sizeof(le));
	}
	vec_clear(ids);

	hlen = snprintf(hdr, sizeof(hdr), "c %010zu %010zu\n", count, idoff);
	if (hlen < 0 || (size_t)hlen > blk->len)
		return (EPKG_FATAL);
	memcpy(blk->d, hdr, (size_t)hlen);

	ret = fdb_write_block(outfd, sb_str(blk), blk->len, &b->off, &b->len);
	sb_reset(blk);

	return (ret);
}

int
pkg_filesdb_pack(int list_fd, int out_fd)
{
	FILE *fp;
	char **dirs = NULL;
	size_t ndirs = 0, i;
	c_charv_t pkgnames = vec_init(), pkgvers = vec_init();
	sb_t arena = sb_init();
	fdbentv_t ents = vec_init();
	fdbblockv_t blocks = vec_init();
	sb_t blk = sb_init();
	fdbidv_t ids = vec_init();
	char *line = NULL;
	size_t linecap = 0;
	ssize_t linelen;
	bool in_dict = true;
	int cur_pkg = -1, cur_dir = -1;
	char header[256];
	size_t hlen;
	off_t pkgtable_off, index_off;
	size_t pkgtable_len;
	int ret = EPKG_FATAL;

	fp = fdopen(dup(list_fd), "r");
	if (fp == NULL)
		return (EPKG_FATAL);
	rewind(fp);

	while ((linelen = getline(&line, &linecap, fp)) > 0) {
		if (linelen > 0 && line[linelen - 1] == '\n')
			line[--linelen] = '\0';

		if (linelen == 0) {
			in_dict = false;
			cur_pkg = -1;
			cur_dir = -1;
			continue;
		}

		if (in_dict) {
			long prefix_len;
			char *space = strchr(line, ' ');
			char *dir;

			if (space == NULL) {
				dir = xstrdup(line);
			} else {
				prefix_len = strtol(line, &space, 10);
				while (*space == ' ')
					space++;
				if (prefix_len < 0)
					prefix_len = 0;
				if (ndirs > 0 &&
				    prefix_len > (long)strlen(dirs[ndirs - 1]))
					prefix_len = strlen(dirs[ndirs - 1]);
				dir = xmalloc((ndirs > 0 ? prefix_len : 0) +
				    strlen(space) + 1);
				if (ndirs > 0)
					memcpy(dir, dirs[ndirs - 1], prefix_len);
				strcpy(dir + (ndirs > 0 ? prefix_len : 0), space);
			}
			dirs = xrealloc(dirs, (ndirs + 1) * sizeof(char *));
			dirs[ndirs++] = dir;
			continue;
		}

		if (line[0] == '>') {
			cur_dir = (int)strtol(line + 1, NULL, 10);
			continue;
		}

		if (cur_pkg == -1) {
			char *name, *version;

			fdb_split_pkg(line, &name, &version);
			vec_push(&pkgnames, name);
			vec_push(&pkgvers, version);
			cur_pkg = (int)pkgnames.len - 1;
			continue;
		}

		if (cur_dir < 0 || (size_t)cur_dir >= ndirs)
			continue;

		struct fdb_ent e = {
			.dir = (uint32_t)cur_dir,
			.pkg = (uint32_t)cur_pkg,
			.off = fdb_arena_add(&arena, line),
		};
		vec_push(&ents, e);
	}

	/* The directories of the listing are sorted: sorting by (directory,
	 * basename) gives the paths in order. */
	if (ents.len > 1) {
		fdb_sort_arena = &arena;
		qsort(ents.d, ents.len, sizeof(struct fdb_ent), fdb_ent_cmp);
	}

	/* Header, patched with the real offsets once everything is written. */
	hlen = snprintf(header, sizeof(header), FDB_HEADER_FMT, FILESDB_VERSION,
	    0U, 0LL, 0LL, 0LL);
	if (write(out_fd, header, hlen) != (ssize_t)hlen)
		goto cleanup;

	/* Package table: one "name version" line per package. */
	sb_t pt = sb_init();
	for (i = 0; i < pkgnames.len; i++)
		sb_printf(&pt, "%s %s\n", pkgnames.d[i], pkgvers.d[i]);
	if (fdb_write_block(out_fd, sb_str(&pt), pt.len, &pkgtable_off,
	    &pkgtable_len) != EPKG_OK) {
		sb_fini(&pt);
		goto cleanup;
	}
	sb_fini(&pt);

	{
	char prevpath[MAXPATHLEN];

	prevpath[0] = '\0';
	for (i = 0; i < ents.len; i++) {
		const char *base = fdb_arena_get(&arena, ents.d[i].off);
		const char *dir = dirs[ents.d[i].dir];
		char path[MAXPATHLEN];
		size_t common = 0;
		int len;

		if (dir[0] == '\0')
			len = snprintf(path, sizeof(path), "%s", base);
		else if (dir[strlen(dir) - 1] == '/')
			len = snprintf(path, sizeof(path), "%s%s", dir, base);
		else
			len = snprintf(path, sizeof(path), "%s/%s", dir, base);
		if (len < 0 || (size_t)len >= sizeof(path))
			continue;

		if (blk.len == 0) {
			struct fdb_block b = { .first = xstrdup(path) };

			vec_push(&blocks, b);
			prevpath[0] = '\0';
			vec_clear(&ids);
			/* placeholder for "c <count> <ids offset>", patched
			 * once the block is complete */
			sb_printf(&blk, "c %010zu %010zu\n", (size_t)0,
			    (size_t)0);
		}
		while (prevpath[common] != '\0' && path[common] != '\0' &&
		    prevpath[common] == path[common])
			common++;
		sb_printf(&blk, "%zu %s\n", common, path + common);
		vec_push(&ids, (uint32_t)ents.d[i].pkg);
		memcpy(prevpath, path, (size_t)len + 1);

		if (blk.len >= FDB_BLOCK_SIZE) {
			if (fdb_flush_block(out_fd, &blk, &ids, &blocks) !=
			    EPKG_OK)
				goto cleanup;
			prevpath[0] = '\0';
		}
	}
	}
	if (blk.len > 0) {
		if (fdb_flush_block(out_fd, &blk, &ids, &blocks) != EPKG_OK)
			goto cleanup;
	}
	sb_fini(&blk);
	vec_free(&ids);

	index_off = lseek(out_fd, 0, SEEK_END);
	for (i = 0; i < blocks.len; i++) {
		char *iline;

		xasprintf(&iline, "%010lld %010zu %s\n",
		    (long long)blocks.d[i].off, blocks.d[i].len,
		    blocks.d[i].first);
		if (write(out_fd, iline, strlen(iline)) !=
		    (ssize_t)strlen(iline)) {
			free(iline);
			goto cleanup;
		}
		free(iline);
	}

	hlen = snprintf(header, sizeof(header), FDB_HEADER_FMT, FILESDB_VERSION,
	    (unsigned)blocks.len, (long long)pkgtable_off,
	    (long long)pkgtable_len, (long long)index_off);
	if (pwrite(out_fd, header, hlen, 0) != (ssize_t)hlen)
		goto cleanup;

	ret = EPKG_OK;

cleanup:
	for (i = 0; i < ndirs; i++)
		free(dirs[i]);
	free(dirs);
	for (i = 0; i < blocks.len; i++)
		free(blocks.d[i].first);
	vec_free(&blocks);
	vec_free(&ents);
	sb_fini(&arena);
	vec_free_and_free(&pkgnames, free);
	vec_free_and_free(&pkgvers, free);
	sb_fini(&blk);
	free(line);
	fclose(fp);

	return (ret);
}

static bool
fdb_read_header(int fd, struct pkg_filesdb *fdb)
{
	FILE *fp;
	char *line = NULL;
	size_t cap = 0;
	ssize_t len;
	bool ok = false;

	fp = fdopen(dup(fd), "r");
	if (fp == NULL)
		return (false);
	rewind(fp);
	if ((len = getline(&line, &cap, fp)) <= 0 ||
	    strncmp(line, FILESDB_MAGIC, strlen(FILESDB_MAGIC)) != 0)
		goto out;
	while ((len = getline(&line, &cap, fp)) > 0) {
		unsigned version;
		long long val;

		if (len == 1)
			break;
		if (sscanf(line, "version %u", &version) == 1)
			;
		else if (sscanf(line, "nblocks %u", &fdb->nblocks) == 1)
			;
		else if (sscanf(line, "pkgtable %lld %zu", &val,
		    &fdb->pkgtable_len) == 2)
			fdb->pkgtable_off = (off_t)val;
		else if (sscanf(line, "index %lld", &val) == 1)
			fdb->index_off = (off_t)val;
	}
	ok = true;
out:
	free(line);
	fclose(fp);

	return (ok);
}

struct pkg_filesdb *
pkg_filesdb_open(int fd)
{
	struct pkg_filesdb *fdb;
	char *block;
	size_t blen, i;
	char *line, *saveptr;

	fdb = xcalloc(1, sizeof(*fdb));
	fdb->fd = fd;

	if (!fdb_read_header(fd, fdb) || fdb->pkgtable_off == 0 ||
	    fdb->index_off == 0)
		goto fail;

	block = fdb_read_block(fd, fdb->pkgtable_off, fdb->pkgtable_len,
	    &blen);
	if (block == NULL)
		goto fail;

	for (line = strtok_r(block, "\n", &saveptr); line != NULL;
	    line = strtok_r(NULL, "\n", &saveptr)) {
		char *name, *version;

		fdb_split_pkg(line, &name, &version);
		fdb->names = xrealloc(fdb->names,
		    (fdb->npkgs + 1) * sizeof(char *));
		fdb->versions = xrealloc(fdb->versions,
		    (fdb->npkgs + 1) * sizeof(char *));
		fdb->names[fdb->npkgs] = name;
		fdb->versions[fdb->npkgs] = version;
		fdb->npkgs++;
	}
	free(block);

	if (fdb->nblocks == 0)
		return (fdb);

	block = fdb_read_block(fd, fdb->index_off,
	    (size_t)(lseek(fd, 0, SEEK_END) - fdb->index_off), &blen);
	if (block == NULL)
		goto fail;
	for (line = strtok_r(block, "\n", &saveptr); line != NULL;
	    line = strtok_r(NULL, "\n", &saveptr)) {
		struct fdb_block b;
		char *rest;

		if (fdb->blocks.len >= fdb->nblocks)
			break;
		b.off = (off_t)strtoll(line, &rest, 10);
		b.len = (size_t)strtoll(rest, &rest, 10);
		while (*rest == ' ')
			rest++;
		b.first = xstrdup(rest);
		vec_push(&fdb->blocks, b);
	}
	free(block);
	(void)i;

	if (fdb->blocks.len == 0 && fdb->nblocks != 0)
		goto fail;

	return (fdb);

fail:
	pkg_filesdb_free(fdb);

	return (NULL);
}

void
pkg_filesdb_free(struct pkg_filesdb *fdb)
{
	size_t i;

	if (fdb == NULL)
		return;
	for (i = 0; i < fdb->npkgs; i++) {
		free(fdb->names[i]);
		free(fdb->versions[i]);
	}
	free(fdb->names);
	free(fdb->versions);
	for (i = 0; i < fdb->blocks.len; i++)
		free(fdb->blocks.d[i].first);
	vec_free(&fdb->blocks);
	vec_free(&fdb->match_names);
	vec_free(&fdb->match_versions);
	free(fdb);
}

/*
 * Walk the entries of the block at index idx.  The entries are front coded
 * against the previous path of the block, so the paths are rebuilt in a
 * stack buffer: no allocation happens per entry.
 */
static int
fdb_scan_block(struct pkg_filesdb *fdb, size_t idx,
    int (*cb)(const char *, int, void *), void *ud)
{
	struct fdb_block *b = &fdb->blocks.d[idx];
	char path[MAXPATHLEN];
	char *block, *p, *end, *idp;
	size_t blen, prevlen = 0, count = 0, idoff = 0, i;
	int stop = 0;

	block = fdb_read_block(fdb->fd, b->off, b->len, &blen);
	if (block == NULL)
		return (EPKG_FATAL);

	/* "c <count> <ids offset>" */
	if (sscanf(block, "c %zu %zu", &count, &idoff) != 2 ||
	    idoff > blen) {
		free(block);
		return (EPKG_FATAL);
	}
	p = memchr(block, '\n', blen);
	if (p == NULL) {
		free(block);
		return (EPKG_FATAL);
	}
	p++;
	idp = block + idoff;
	end = idp;

	path[0] = '\0';
	for (i = 0; i < count && p < end; i++) {
		char *nl, *q;
		unsigned long common = 0;
		size_t suffix_len;
		uint32_t pkg;

		nl = memchr(p, '\n', (size_t)(end - p));
		if (nl == NULL)
			break;
		q = p;
		while (q < nl && *q >= '0' && *q <= '9')
			common = common * 10 + (unsigned long)(*q++ - '0');
		if (q == nl || *q != ' ' || idp + 4 > block + blen) {
			p = nl + 1;
			continue;
		}
		q++;
		suffix_len = (size_t)(nl - q);

		if (common > prevlen)
			common = prevlen;
		if (common + suffix_len + 1 > sizeof(path)) {
			p = nl + 1;
			continue;
		}
		memcpy(path + common, q, suffix_len);
		path[common + suffix_len] = '\0';
		prevlen = common + suffix_len;
		idp += 4;
		pkg = (uint32_t)(unsigned char)idp[-4] |
		    (uint32_t)(unsigned char)idp[-3] << 8 |
		    (uint32_t)(unsigned char)idp[-2] << 16 |
		    (uint32_t)(unsigned char)idp[-1] << 24;

		p = nl + 1;
		if ((size_t)pkg >= fdb->npkgs)
			continue;
		if (cb(path, (int)pkg, ud) != 0) {
			stop = 1;
			break;
		}
	}
	free(block);

	return (stop ? EPKG_END : EPKG_OK);
}

struct fdb_lookup_ctx {
	const char	*path;
	struct pkg_filesdb *fdb;
};

static int
fdb_lookup_cb(const char *path, int pkg, void *ud)
{
	struct fdb_lookup_ctx *ctx = ud;

	if (!STREQ(path, ctx->path))
		return (0);
	vec_push(&ctx->fdb->match_names, (void *)ctx->fdb->names[pkg]);
	vec_push(&ctx->fdb->match_versions, (void *)ctx->fdb->versions[pkg]);

	return (0);
}

size_t
pkg_filesdb_lookup(struct pkg_filesdb *fdb, const char *path,
    const char ***names, const char ***versions)
{
	struct fdb_lookup_ctx ctx = { .path = path, .fdb = fdb };
	size_t lo = 0, hi = fdb->blocks.len;

	vec_clear(&fdb->match_names);
	vec_clear(&fdb->match_versions);

	/* Last block whose first path is not greater than the wanted path */
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;

		if (strcmp(fdb->blocks.d[mid].first, path) <= 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo == 0)
		return (0);

	fdb_scan_block(fdb, lo - 1, fdb_lookup_cb, &ctx);

	if (names != NULL)
		*names = (const char **)fdb->match_names.d;
	if (versions != NULL)
		*versions = (const char **)fdb->match_versions.d;

	return (fdb->match_names.len);
}

struct fdb_walk_ctx {
	struct pkg_filesdb *fdb;
	int (*cb)(const char *, const char *, const char *, void *);
	void *ud;
};

static int
fdb_walk_cb(const char *path, int pkg, void *ud)
{
	struct fdb_walk_ctx *ctx = ud;

	return (ctx->cb(path, ctx->fdb->names[pkg], ctx->fdb->versions[pkg],
	    ctx->ud));
}

int
pkg_filesdb_foreach(struct pkg_filesdb *fdb,
    int (*cb)(const char *, const char *, const char *, void *), void *ud)
{
	struct fdb_walk_ctx ctx = { .fdb = fdb, .cb = cb, .ud = ud };
	size_t i;

	for (i = 0; i < fdb->blocks.len; i++) {
		if (fdb_scan_block(fdb, i, fdb_walk_cb, &ctx) == EPKG_END)
			break;
	}

	return (EPKG_OK);
}

/*
 * Compute the shortest string which is greater than every string starting
 * with prefix, by incrementing its last byte.  An empty result means there
 * is no upper bound.
 */
static void
fdb_prefix_upper(const char *prefix, char *upper, size_t size)
{
	size_t len = strlen(prefix);

	while (len > 0) {
		unsigned char c = (unsigned char)prefix[len - 1];

		if (c != 0xff) {
			if (len + 1 > size)
				break;
			memcpy(upper, prefix, len - 1);
			upper[len - 1] = (char)(c + 1);
			upper[len] = '\0';
			return;
		}
		len--;
	}
	upper[0] = '\0';
}

/* Blocks which can hold a path starting with prefix, [*first, *last). */
static void
fdb_prefix_range(struct pkg_filesdb *fdb, const char *prefix, size_t *first,
    size_t *last)
{
	char upper[MAXPATHLEN];
	size_t lo, hi;

	*first = 0;
	*last = fdb->blocks.len;
	if (prefix[0] == '\0')
		return;

	/* First block which may hold a path greater than or equal to prefix */
	lo = 0;
	hi = fdb->blocks.len;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;

		if (strcmp(fdb->blocks.d[mid].first, prefix) < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo < fdb->blocks.len && strcmp(fdb->blocks.d[lo].first, prefix) == 0)
		*first = lo;
	else if (lo > 0)
		*first = lo - 1;
	else
		*first = 0;

	/* First block which cannot hold a path starting with prefix */
	fdb_prefix_upper(prefix, upper, sizeof(upper));
	if (upper[0] == '\0')
		return;
	lo = 0;
	hi = fdb->blocks.len;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;

		if (strcmp(fdb->blocks.d[mid].first, upper) < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	*last = lo;
	if (*last < fdb->blocks.len &&
	    strcmp(fdb->blocks.d[*last].first, upper) < 0)
		(*last)++;
	if (*last < *first)
		*last = *first;
}

struct fdb_glob_ctx {
	struct pkg_filesdb *fdb;
	const char *pattern;
	const char *dirpat;	/* NULL when the pattern has no directory */
	const char *fnpat;	/* what comes after the last slash */
	size_t dirlen;
	bool dir_exact;
	bool fn_has_wild;
	int (*cb)(const char *, const char *, const char *, void *);
	void *ud;
};

/* Does s contain something fnmatch(3) interprets? */
static bool
fdb_has_wildcard(const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (strchr("*?[\\", s[i]) != NULL)
			return (true);

	return (false);
}

/*
 * Most of the entries are rejected by their file name alone: only fall back
 * to a full fnmatch(3) when the directory pattern itself needs one.
 */
static int
fdb_glob_cb(const char *path, int pkg, void *ud)
{
	struct fdb_glob_ctx *ctx = ud;
	const char *base = strrchr(path, '/');

	base = base == NULL ? path : base + 1;
	if (ctx->fn_has_wild) {
		if (fnmatch(ctx->fnpat, base, 0) != 0)
			return (0);
	}
	else if (!STREQ(base, ctx->fnpat))
		return (0);

	if (ctx->dirpat != NULL) {
		if (ctx->dir_exact) {
			/* the last slash of the path must be the one of the
			 * pattern, so that the directory part is identical */
			if (base != path + ctx->dirlen + 1 ||
			    strncmp(path, ctx->dirpat, ctx->dirlen) != 0)
				return (0);
		}
		else if (fnmatch(ctx->pattern, path, 0) != 0)
			return (0);
	}

	return (ctx->cb(path, ctx->fdb->names[pkg],
	    ctx->fdb->versions[pkg], ctx->ud));
}

int
pkg_filesdb_glob(struct pkg_filesdb *fdb, const char *pattern,
    int (*cb)(const char *, const char *, const char *, void *), void *ud)
{
	struct fdb_glob_ctx ctx = {
		.fdb = fdb,
		.pattern = pattern,
		.cb = cb,
		.ud = ud,
	};
	const char *slash;
	char prefix[MAXPATHLEN];
	size_t i, first, last;

	slash = strrchr(pattern, '/');
	if (slash != NULL) {
		ctx.dirpat = pattern;
		ctx.dirlen = (size_t)(slash - pattern);
		ctx.fnpat = slash + 1;
		ctx.dir_exact = !fdb_has_wildcard(pattern, ctx.dirlen);
	}
	else
		ctx.fnpat = pattern;
	ctx.fn_has_wild = fdb_has_wildcard(ctx.fnpat, strlen(ctx.fnpat));

	/* Keep the bytes which cannot be interpreted by fnmatch(3) */
	for (i = 0; pattern[i] != '\0' && i < sizeof(prefix) - 1; i++) {
		if (strchr("*?[\\", pattern[i]) != NULL)
			break;
		prefix[i] = pattern[i];
	}
	prefix[i] = '\0';

	fdb_prefix_range(fdb, prefix, &first, &last);
	for (i = first; i < last; i++) {
		if (fdb_scan_block(fdb, i, fdb_glob_cb, &ctx) == EPKG_END)
			break;
	}

	return (EPKG_OK);
}
