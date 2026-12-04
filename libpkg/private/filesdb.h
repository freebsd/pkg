/*-
 * Copyright (c) 2026 Baptiste Daroussin <bapt@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef _FILESDB_H
#define _FILESDB_H

#include <stdbool.h>
#include <stddef.h>

/*
 * Compressed and seekable form of the file listing of a repository.
 *
 * The paths are stored sorted, split over blocks of a few hundred kilobytes
 * compressed independently, with an index giving the first path of every
 * block.  Looking a path up is then a binary search in the index followed by
 * the decompression of a single block, instead of decompressing and walking
 * the whole listing.
 *
 * Layout, everything but the blocks is plain text so that the format stays
 * readable and does not depend on the endianness:
 *
 *	PKGFDB1
 *	version 1
 *	nblocks <count>
 *	pkgtable <offset> <length>
 *	index <offset>
 *	<blank line>
 *	<pkgtable block>
 *	<blocks>
 *	index: one "<offset> <length> <first path>" line per block
 *
 * A path block holds a "c <count> <ids offset>" line, then the paths, then
 * one 32 bit little endian package identifier per path: the identifiers are
 * a column of their own instead of being written next to the paths.
 */

#define FILESDB_MAGIC		"PKGFDB1"
#define FILESDB_VERSION		1

struct pkg_filesdb;

/* Turn the plain listing written by pkg repo -l into the packed form. */
int pkg_filesdb_pack(int list_fd, int out_fd);

/* NULL when the content is not a file listing database. */
struct pkg_filesdb *pkg_filesdb_open(int fd);
void pkg_filesdb_free(struct pkg_filesdb *fdb);

/*
 * Exact lookup: returns the number of packages providing the path, and
 * points the given pointers at the package table entries.
 */
size_t pkg_filesdb_lookup(struct pkg_filesdb *fdb, const char *path,
    const char ***names, const char ***versions);

/*
 * Walk every path of the listing, calling cb(path, name, version, ud).
 * Iteration stops as soon as cb returns non-zero.
 */
int pkg_filesdb_foreach(struct pkg_filesdb *fdb,
    int (*cb)(const char *, const char *, const char *, void *), void *ud);

/*
 * Walk the paths matching the fnmatch(3) pattern.  When the pattern starts
 * with a literal prefix, only the blocks covering the paths beginning with
 * that prefix are decompressed.
 */
int pkg_filesdb_glob(struct pkg_filesdb *fdb, const char *pattern,
    int (*cb)(const char *, const char *, const char *, void *), void *ud);

#endif
