/*-
 * SPDX-License-Identifier: LicenseRef-scancode-bsd-unchanged
 *
 * Copyright (c) 2020-2023 Baptiste Daroussin <bapt@FreeBSD.org>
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

#include <stdio.h>
#include <errno.h>

#include "pkg.h"
#include "private/pkg.h"
#include "private/event.h"
#include "private/utils.h"
#include "private/fetch.h"

int
file_open(struct pkg_repo *repo, struct fetch_item *fi)
{
	struct stat st;
	const char *u = fi->url;
	size_t len = strlen(u);

	if (len > 5)
		u += 5; /* file: */
	if (len < 8) {
		pkg_emit_error("Invalid URL: '%s', "
		    "file://<absolutepath> expected", fi->url);
		return (EPKG_FATAL);
	}
	if (strncmp(u, "//", 2) != 0) {
		pkg_emit_error("Invalid URL: '%s'", fi->url);
		return (EPKG_FATAL);
	}
	u+=2;
	/* if we don't have a '/' it means we have a host FQDN component, otherwise just proceed */
	/* we can fetch local files only, so we accept the localhost FQDN */
	/* TODO: consider accepting gethostname/getdomainname and combinations of these. */
	if (*u != '/') {
		char fqdn[256];
		char *path = strchr(u+1, '/');
		size_t fqdn_len;

		if (path == NULL) {
			pkg_emit_error("Invalid URL: '%s',\n"
					"file:///<path> or file://localhost/<path> expected.", fi->url);
			return (EPKG_FATAL);
		}

		/* Calculate the length of the hostname component safely */
		fqdn_len = path - u;
		if (fqdn_len >= sizeof(fqdn)) {
			pkg_emit_error("Invalid URL: '%s', hostname component too long\n"
					"file:///<path> or file://localhost/<path> expected.", fi->url);
			return (EPKG_FATAL);
		}

		/* Use snprintf for safe bounded copy with guaranteed null-termination */
		snprintf(fqdn, sizeof(fqdn), "%.*s", (int)fqdn_len, u);

		if (0 != strncmp("localhost", fqdn, sizeof(fqdn))) {
			pkg_emit_error("Invalid URL: '%s'\n"
					"file:///<path> or file://localhost/<path> expected.", fi->url);
			return (EPKG_FATAL);
		}
		u = path;
	}
	if (stat(u, &st) == -1) {
		if (!repo->silent)
			pkg_emit_error("%s: %s", fi->url,
			    strerror(errno));
		return (EPKG_FATAL);
	}
	fi->size = st.st_size;
	if (st.st_mtime <= fi->mtime)
		return (EPKG_UPTODATE);

	pkg_dbg(PKG_DBG_FETCH, 1,  "mtime: local %ld, remote %ld", st.st_mtime, fi->mtime);
	repo->fh = fopen(u, "re");
	if (repo->fh == NULL)
		return (EPKG_FATAL);
	/* Resume past what was already fetched */
	if (fi->offset > 0 && fseeko(repo->fh, fi->offset, SEEK_SET) == -1) {
		pkg_emit_errno("fseeko", u);
		return (EPKG_FATAL);
	}
	fi->mtime = st.st_mtime;
	return (EPKG_OK);
}

void
fh_close(struct pkg_repo *repo)
{
	if (repo->fh != NULL)
		fclose(repo->fh);
	repo->fh = NULL;
}

/*
 * The server sends the whole file.  To resume a partial transfer, we'll just
 * discard the leading bits that we already have to avoid churn but keep the
 * connection in step with the server.
 */
int
stdio_discard(struct pkg_repo *repo, struct fetch_item *fi, off_t from)
{
	char buf[8192];
	off_t discard;
	size_t r;

	/*
	 * Data starting past what we have would leave a hole, but none of our
	 * protocols will do that intentionally.
	 */
	if (from > (fi->offset > 0 ? fi->offset : 0)) {
		pkg_emit_error("%s: the server did not send the range asked "
		    "for", fi->url);
		return (EPKG_FATAL);
	}
	discard = fi->offset;
	if (fi->size > 0 && fi->size < discard)
		discard = fi->size;
	discard -= from;
	while (discard > 0) {
		r = fread(buf, 1, discard < (off_t)sizeof(buf) ?
		    (size_t)discard : sizeof(buf), repo->fh);
		if (r == 0) {
			pkg_emit_error("An error occurred while fetching "
			    "package");
			return (EPKG_FATAL);
		}
		discard -= r;
	}
	if (fi->size > 0 && fi->offset > fi->size) {
		pkg_emit_error("fetch size does not match expected "
		    "package size");
		return (EPKG_FATAL);
	}

	return (EPKG_OK);
}

int
stdio_fetch(struct pkg_repo *repo, int dest, struct fetch_item *fi)
{
	char buf[8192];
	size_t buflen = 0, left = 0;
	off_t done = 0, r;

	pkg_emit_fetch_begin(fi->url);
	pkg_emit_progress_start(NULL);
	if (fi->offset > 0)
		done += fi->offset;
	buflen = sizeof(buf);
	left = sizeof(buf);
	if (fi->size > 0)
		left = fi->size - done;
	if (fi->max_size > 0) {
		if (done > fi->max_size) {
			pkg_emit_error("fetch exceeds configured size limit");
			return (EPKG_FATAL);
		}
		if (fi->size == 0 || left > fi->max_size - done)
			left = fi->max_size - done;
	}
	if (fi->expected_size > 0) {
		if (done > fi->expected_size) {
			pkg_emit_error("fetch exceeds expected package size");
			return (EPKG_FATAL);
		}
		if (fi->size == 0 || left > fi->expected_size - done)
			left = fi->expected_size - done;
	}

	while ((r = fread(buf, 1, left < buflen ? left : buflen, repo->fh)) > 0) {
		if (write(dest, buf, r) != r) {
			pkg_emit_errno("write", "");
			return (EPKG_FATAL);
		}
		done += r;
		if (fi->size > 0 || fi->max_size > 0 || fi->expected_size > 0) {
			left -= r;
		}
		if (fi->size > 0) {
			pkg_dbg(PKG_DBG_FETCH, 1, "Read status: %jd over %jd", (intmax_t)done, (intmax_t)fi->size);
		} else
			pkg_dbg(PKG_DBG_FETCH, 1,  "Read status: %jd", (intmax_t)done);
		if (fi->size > 0 && pkg_emit_progress_tick(done, fi->size))
			return (EPKG_CANCEL);
	}
	/*
	 * The size of a transfer is not always known in advance (chunked
	 * transfer encoding) and a transfer can end before the announced
	 * size: close the progress bar in all cases.
	 */
	pkg_emit_progress_tick(done, done);
	if (fi->max_size > 0 && done == fi->max_size &&
	    (fi->size == 0 || fi->size > fi->max_size)) {
		pkg_emit_error("fetch exceeds configured size limit");
		return (EPKG_FATAL);
	}
	if (fi->expected_size > 0 && done == fi->expected_size &&
	    (fi->size == 0 || fi->size > fi->expected_size) &&
	    fgetc(repo->fh) != EOF) {
		pkg_emit_error("fetch exceeds expected package size");
		return (EPKG_FATAL);
	}
	if (ferror(repo->fh)) {
		pkg_emit_error("An error occurred while fetching package");
		return(EPKG_FATAL);
	}
	if (fi->expected_size > 0 && done != fi->expected_size) {
		pkg_emit_error("fetch size does not match expected package size");
		return (EPKG_FATAL);
	}
	return (EPKG_OK);
}
