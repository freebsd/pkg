/*-
 * Copyright (c) 2011-2013 Baptiste Daroussin <bapt@FreeBSD.org>
 * Copyright (c) 2011-2012 Julien Laffaye <jlaffaye@FreeBSD.org>
 * Copyright (c) 2011-2012 Marin Atanasov Nikolov <dnaeon@gmail.com>
 * Copyright (c) 2012-2013 Matthew Seaman <matthew@FreeBSD.org>
 * Copyright (c) 2014 Vsevolod Stakhov <vsevolod@FreeBSD.org>
 * Copyright (c) 2023 Serenity Cyber Security, LLC
 *                    Author: Gleb Popov <arrowd@FreeBSD.org>
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer
 *    in this position and unchanged.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR(S) ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR(S) BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <sys/stat.h>
#include <sys/param.h>
#include <sys/mman.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>

#include <libgen.h>

#include "pkg.h"
#include "private/event.h"
#include "private/utils.h"
#include "private/pkgdb.h"
#include "private/pkg.h"
#include "binary.h"

extern struct pkg_ctx ctx;

static const char *
pkg_repo_binary_file_path(struct pkg_repo *repo)
{
	const char *packagesite = pkg_repo_url(repo);

	if (strncasecmp(packagesite, "file:/", 6) != 0)
		return (NULL);
	packagesite += 6;
	/*
	 * Collapse extra leading slashes so realpath(3) produces a single
	 * leading slash on implementations like musl that preserve "//".
	 */
	while (packagesite[0] == '/' && packagesite[1] == '/')
		packagesite++;
	return (packagesite);
}

static int
pkg_repo_binary_cache_path(struct pkg *pkg, char *dest, size_t destlen)
{
	const char *ext = NULL;
	struct stat st;

	if (pkg->repopath != NULL)
		ext = strrchr(pkg->repopath, '.');
	/* the extension belongs to the last path component only */
	if (ext != NULL && strchr(ext, '/') != NULL)
		ext = NULL;

	if (ext != NULL) {
		/*
		 * The real naming scheme:
		 * <cachedir>/<name>-<version>-<checksum>.txz
		 */
		pkg_snprintf(dest, destlen, "%S/%n-%v%S%z%S",
		    ctx.cachedir, pkg, pkg, PKG_HASH_SEPSTR, pkg, ext);
	} else {
		pkg_snprintf(dest, destlen, "%S/%n-%v%S%z", ctx.cachedir, pkg,
		    pkg, PKG_HASH_SEPSTR, pkg);
	}

	if (stat(dest, &st) == -1 || pkg->pkgsize != st.st_size)
		return (EPKG_FATAL);

	return (EPKG_OK);
}

/*
 * The packages of a file:// repository are used in place, unless:
 * - they are only fetched (pkg fetch, pkg install -F, pkg upgrade -F), in
 *   which case they are copied into the cache unless they are in the cache
 *   directory already;
 * - the package file in the file:// repository is gone, but a cached copy
 *   of the expected size already exists in the cache directory.
 */
static bool
pkg_repo_binary_in_place(struct pkg_repo *repo, struct pkg *pkg)
{
	char path[MAXPATHLEN], realpkg[MAXPATHLEN], realcache[MAXPATHLEN];
	char cached[MAXPATHLEN];
	const char *repopath;
	size_t len;

	repopath = pkg_repo_binary_file_path(repo);
	if (repopath == NULL)
		return (false);

	snprintf(path, sizeof(path), "%s/%s", repopath, pkg->repopath);
	if (!ctx.fetch_only) {
		if (access(path, F_OK) == -1 &&
		    pkg_repo_binary_cache_path(pkg, cached, sizeof(cached)) == EPKG_OK)
			return (false);
		return (true);
	}

	/* A missing package is reported as such by the in place code path */
	if (realpath(path, realpkg) == NULL)
		return (true);
	if (realpath(ctx.cachedir, realcache) == NULL)
		return (false);
	len = strlen(realcache);
	return (len > 0 && strncmp(realpkg, realcache, len) == 0 &&
	    (realcache[len - 1] == '/' || realpkg[len] == '/'));
}

int
pkg_repo_binary_get_cached_name(struct pkg_repo *repo, struct pkg *pkg,
	char *dest, size_t destlen)
{
	const char *repopath;

	if (pkg_repo_binary_in_place(repo, pkg)) {
		repopath = pkg_repo_binary_file_path(repo);
		snprintf(dest, destlen, "%s/%s", repopath, pkg->repopath);
		return (EPKG_OK);
	}

	return (pkg_repo_binary_cache_path(pkg, dest, destlen));
}

static int
pkg_repo_binary_create_symlink(struct pkg *pkg, const char *fname,
	const char *dir)
{
	const char *ext, *dest_fname;
	char link_dest_tmp[MAXPATHLEN], link_dest[MAXPATHLEN];
	char link_target[MAXPATHLEN];
	struct stat st;
	ssize_t link_len;
	size_t dirlen;

	/* Create symlink from full pkgname */
	ext = strrchr(fname, '.');
	pkg_snprintf(link_dest, sizeof(link_dest), "%S/%n-%v%S",
		dir, pkg, pkg, ext ? ext : "");
	snprintf(link_dest_tmp, sizeof(link_dest_tmp), "%s.new", link_dest);

	/* The target is relative to dir, which fname may be below of */
	dirlen = strlen(dir);
	if (strncmp(fname, dir, dirlen) == 0 && fname[dirlen] == '/')
		dest_fname = fname + dirlen + 1;
	else if ((dest_fname = strrchr(fname, '/')) != NULL)
		++dest_fname;
	else
		dest_fname = fname;

	/* Check if symlink already exists and points to the same target */
	if (lstat(link_dest, &st) == 0) {
		if (S_ISLNK(st.st_mode)) {
			link_len = readlink(link_dest, link_target,
			    sizeof(link_target) - 1);
			if (link_len > 0) {
				link_target[link_len] = '\0';
				if (STREQ(link_target, dest_fname))
					return (EPKG_OK);
			}
			pkg_debug(1, "Replacing symlink %s (was -> %s, now -> %s)",
			    link_dest, link_target, dest_fname);
		}
		(void)unlink(link_dest);
	}

	(void)unlink(link_dest_tmp);

	if (symlink(dest_fname, link_dest_tmp) == -1) {
		pkg_emit_errno("symlink", link_dest);
		return (EPKG_FATAL);
	}

	if (rename(link_dest_tmp, link_dest) == -1) {
		pkg_emit_errno("rename", link_dest);
		unlink(link_dest_tmp);
		return (EPKG_FATAL);
	}

	return (EPKG_OK);
}

static int
pkg_repo_binary_try_fetch(struct pkg_repo *repo, struct pkg *pkg,
	bool already_tried, bool mirror, const char *destdir, bool symlink)
{
	char dest[MAXPATHLEN];
	char *dir = NULL;
	char *alldir = NULL;
	bool fetched = false;
	bool local_repo;
	struct stat st;
	const char *packagesite = NULL;
	ssize_t offset = -1;
	int retval;

	int retcode = EPKG_OK;

	assert((pkg->type & PKG_REMOTE) == PKG_REMOTE);

	/*
	 * The catalogue is validated on update, but the fields below are
	 * used to build paths under the cache directory, so refuse to
	 * work with anything that could escape it.
	 */
	if (!pkg_is_safe_relative_path(pkg->repopath) ||
	    strchr(pkg->name, '/') != NULL ||
	    strchr(pkg->version, '/') != NULL) {
		pkg_emit_error("%s-%s: invalid package path in repository "
		    "%s: %s", pkg->name, pkg->version, repo->name,
		    pkg->repopath != NULL ? pkg->repopath : "(null)");
		return (EPKG_FATAL);
	}

	/*
	 * In multi-repos the remote URL is stored in pkg[PKG_REPOURL]
	 * For a single attached database the repository URL should be
	 * defined by URL.
	 */
	packagesite = pkg_repo_url(repo);

	if (packagesite == NULL || packagesite[0] == '\0') {
		pkg_emit_error("URL is not defined");
		return (EPKG_FATAL);
	}

	/*
	 * For a file:// repository used in place the "cached" file is the
	 * repository's own package file: it is never fetched, resumed or
	 * deleted, it is only ever verified.
	 */
	local_repo = !mirror && pkg_repo_binary_in_place(repo, pkg);

	if (mirror) {
		const char *cachedir;

		if (destdir != NULL)
			cachedir = destdir;
		else
			cachedir = ctx.cachedir;

		snprintf(dest, sizeof(dest), "%s/%s", cachedir, pkg->repopath);
	}
	else
		pkg_repo_binary_get_cached_name(repo, pkg, dest, sizeof(dest));

	if (local_repo) {
		if (stat(dest, &st) == -1) {
			pkg_emit_error("cached package %s-%s: "
			    "%s%s%s is missing from repo\n",
			    pkg->name, pkg->version, packagesite,
			    packagesite[strlen(packagesite) - 1] == '/' ?
			    "" : "/", pkg->repopath);
			return (EPKG_FATAL);
		}
		goto checksum;
	}

	/* If it is already in the local cachedir, dont bother to
	 * download it */
	if (stat(dest, &st) == 0) {
		/* try to resume */
		if (pkg->pkgsize > st.st_size) {
			offset = st.st_size;
			pkg_debug(1, "Resuming fetch");
		} else {
			goto checksum;
		}
	}

	/* Create the dirs in cachedir */
	dir = get_dirname(xstrdup(dest));
	if ((retcode = pkg_mkdirs(dir)) != EPKG_OK)
		goto cleanup;

	pkg_emit_pkg_fetch_begin(pkg);
	retcode = pkg_fetch_file(repo, pkg->repopath, dest, 0, offset, pkg->pkgsize);

	if (offset == -1)
		fetched = true;

	if (retcode != EPKG_OK)
		goto cleanup;

checksum:
	/*	checksum calculation is expensive, if size does not
		match, skip it and assume failed checksum. */
	if (stat(dest, &st) == -1 || pkg->pkgsize != st.st_size) {
		if (already_tried || local_repo) {
			pkg_emit_error("cached package %s-%s: "
			    "missing or size mismatch, cannot continue\n"
			    "Consider running 'pkg update -f'",
			    pkg->name, pkg->version);
			retcode = EPKG_FATAL;
			goto cleanup;
		}

		unlink(dest);
		free(dir);
		pkg_emit_error("cached package %s-%s: "
		    "missing or size mismatch, fetching from remote",
		    pkg->name, pkg->version);
		return (pkg_repo_binary_try_fetch(repo, pkg, true, mirror, destdir, symlink));
	}
	retval = pkg_checksum_validate_package(dest, pkg->sum);
	if (retval == ENOENT) {
			pkg_emit_error("%s-%s missing "
			    "from repository", pkg->name, pkg->version);
			return EPKG_FATAL;
	}
	if (retval != 0) {
		if (already_tried || fetched || local_repo) {
			pkg_emit_error("%s-%s failed checksum "
			    "from repository", pkg->name, pkg->version);
			retcode = EPKG_FATAL;
		} else {
			pkg_emit_error("cached package %s-%s: "
			    "checksum mismatch, fetching from remote",
			    pkg->name, pkg->version);
			unlink(dest);
			return (pkg_repo_binary_try_fetch(repo, pkg, true, mirror, destdir, symlink));
		}
	}

cleanup:

	if (retcode != EPKG_OK) {
		if (!local_repo)
			unlink(dest);
	} else if (!mirror && dir != NULL) {
		(void)pkg_repo_binary_create_symlink(pkg, dest, dir);
	}
	else if (mirror && symlink && dir != NULL) {
		/* Only the package directory itself is a hash directory */
		alldir = xstrdup(dir);
		char *hashed = strrchr(alldir, '/');
		if (hashed != NULL && STREQ(hashed + 1, PKG_HASH_DIR)) {
			*hashed = '\0';
			(void)pkg_repo_binary_create_symlink(pkg, dest, alldir);
		}
		free(alldir);
	}

	free(dir);

	return (retcode);
}

int
pkg_repo_binary_fetch(struct pkg_repo *repo, struct pkg *pkg)
{
	return (pkg_repo_binary_try_fetch(repo, pkg, false, false, NULL, false));
}

int
pkg_repo_binary_mirror(struct pkg_repo *repo, struct pkg *pkg,
	const char *destdir, bool symlink)
{
	return (pkg_repo_binary_try_fetch(repo, pkg, false, true, destdir, symlink));
}
