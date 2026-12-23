/*-
 * SPDX-License-Identifier: LicenseRef-scancode-bsd-unchanged
 *
 * Copyright (c) 2020-2026 Baptiste Daroussin <bapt@FreeBSD.org>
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

#include <sys/param.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <ctype.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <fetch.h>
#include <paths.h>
#include <poll.h>

#include <bsd_compat.h>

#include "pkg.h"
#include "private/event.h"
#include "private/pkg.h"
#include "private/fetch.h"
#include "private/utils.h"

struct http_mirror {
	struct url *url;
	bool reldoc;
	struct http_mirror *next;
};

/* Append the mirrors of list to the end of *head */
static void
http_mirrors_append(struct http_mirror **head, struct http_mirror *list)
{
	while (*head != NULL)
		head = &(*head)->next;
	*head = list;
}

static void
http_mirrors_free(struct http_mirror *m)
{
	struct http_mirror *next;

	for (; m != NULL; m = next) {
		next = m->next;
		fetchFreeURL(m->url);
		free(m);
	}
}

#define PKG_HTTP_MIRROR_LIST_MAX_SIZE	(1024 * 1024)
#define PKG_HTTP_MIRROR_LIST_MAX_LINE	MAXPATHLEN
#define PKG_HTTP_MIRROR_LIST_MAX_ENTRIES	256

static void
gethttpmirrors(struct pkg_repo *repo, const char *url, bool withdoc) {
	FILE *f;
	char line[PKG_HTTP_MIRROR_LIST_MAX_LINE];
	char *walk;
	size_t linelen, total = 0, nmirrors = 0;
	int c;
	struct http_mirror *m, *new_mirrors = NULL, **tail = &new_mirrors;
	struct url *u;
	bool accepted = false;

	/*
	 * The mirror list is advisory and is not protected by repository
	 * signatures.  Do not reuse its connection so an early error does not
	 * make fclose() drain an arbitrary response body.
	 */
	if ((f = fetchGetURL(url, "c")) == NULL)
		return;

	for (;;) {
		linelen = 0;
		while ((c = fgetc(f)) != EOF) {
			if (++total > PKG_HTTP_MIRROR_LIST_MAX_SIZE) {
				pkg_emit_error("HTTP mirror list exceeds %d bytes",
				    PKG_HTTP_MIRROR_LIST_MAX_SIZE);
				goto done;
			}
			if (c == '\0' || linelen == sizeof(line) - 1) {
				pkg_emit_error("HTTP mirror list contains an invalid line");
				goto done;
			}
			if (c == '\n')
				break;
			line[linelen++] = c;
		}
		if (ferror(f))
			goto done;
		if (linelen == 0 && c == EOF)
			break;
		line[linelen] = '\0';

		if (strncmp(line, "URL:", 4) == 0) {
			walk = line;
			if (linelen > 0 && walk[linelen - 1] == '\r')
				walk[linelen - 1] = '\0';

			walk += 4;
			while (isspace(*walk)) {
				walk++;
			}
			if (*walk == '\0')
				continue;

			if ((u = fetchParseURL(walk)) != NULL) {
				if (nmirrors == PKG_HTTP_MIRROR_LIST_MAX_ENTRIES) {
					fetchFreeURL(u);
					pkg_emit_error("HTTP mirror list has too many entries");
					goto done;
				}
				m = xmalloc(sizeof(struct http_mirror));
				m->reldoc = withdoc;
				m->url = u;
				m->next = NULL;
				*tail = m;
				tail = &m->next;
				nmirrors++;
			}
		}
		if (c == EOF)
			break;
	}
	accepted = true;

done:
	fclose(f);
	if (accepted)
		http_mirrors_append(&repo->http, new_mirrors);
	else
		http_mirrors_free(new_mirrors);
}

/*
 * Append one mirror to a repository's HTTP mirror list. Exposed so that
 * the failover logic in libfetch_open() can be exercised by unit tests
 * without having to run a real HTTP server to serve a mirrorlist.
 */
void
pkg_repo_http_mirror_append(struct pkg_repo *repo, const char *url,
    bool reldoc)
{
	struct http_mirror *m;
	struct url *u;

	u = fetchParseURL(url);
	if (u == NULL)
		return;
	m = xmalloc(sizeof(*m));
	m->url = u;
	m->reldoc = reldoc;
	m->next = NULL;
	http_mirrors_append(&repo->http, m);
}

/*
 * Formats the URL of a fetch item for the diagnostics.  libfetch keeps the
 * port apart from the host, so rebuilding the URL from its components must
 * not forget it.
 */
static const char *
libfetch_format_url(struct url *u, char *buf, size_t len)
{
	if (u->port != 0)
		snprintf(buf, len, "%s://%s%s%s:%d%s", u->scheme, u->user,
		    u->user[0] != '\0' ? "@" : "", u->host, u->port, u->doc);
	else
		snprintf(buf, len, "%s://%s%s%s%s", u->scheme, u->user,
		    u->user[0] != '\0' ? "@" : "", u->host, u->doc);

	return (buf);
}

int
libfetch_open(struct pkg_repo *repo, struct fetch_item *fi)
{
	struct url *u;
	struct url *repourl;
	int64_t max_retry, retry;
	int64_t fetch_timeout;
	char docpath[MAXPATHLEN];
	char urlbuf[MAXPATHLEN + MAXHOSTNAMELEN + 64];
	char zone[MAXHOSTNAMELEN + 24];
	char *doc, *reldoc, *opts;
	struct dns_srvinfo *srv_current = NULL;
	struct http_mirror *http_current = NULL;
	struct url_stat st;
	time_t ims;
	int retcode;
	sb_t fetchOpts = sb_init();

	max_retry = pkg_object_int(pkg_config_get("FETCH_RETRY"));
	if (max_retry < 0)
		max_retry = 0;
	fetch_timeout = pkg_object_int(pkg_config_get("FETCH_TIMEOUT"));

	fetchTimeout = (int)MIN(fetch_timeout, INT_MAX);
	if (fetch_timeout > 0) {
		fetchSpeedLimit = 2 * 1024;	/* 2KB/s, same as curl fetcher */
		fetchSpeedTime = (int)MIN(fetch_timeout, INT_MAX);
	}

	u = fetchParseURL(fi->url);
	if (u == NULL) {
		pkg_emit_error("%s: parse error", fi->url);
		return (EPKG_FATAL);
	}

	repourl = fetchParseURL(repo->url);
	if (repourl == NULL) {
		pkg_emit_error("%s: parse error", repo->url);
		fetchFreeURL(u);
		return (EPKG_FATAL);
	}
	retry = max_retry;
	doc = u->doc;
	reldoc = doc + strlen(repourl->doc);
	fetchFreeURL(repourl);

	ims = fi->mtime;
	u->ims_time = ims;
	if (fi->offset > 0)
		u->offset = fi->offset;

	/* HTTP authentication */
	const char *userpasswd = get_http_auth();
	if (userpasswd != NULL) {
		const char *colon = strchr(userpasswd, ':');
		if (colon != NULL) {
			size_t ulen = colon - userpasswd;
			if (ulen < sizeof(u->user))
				strlcpy(u->user, userpasswd, ulen + 1);
			strlcpy(u->pwd, colon + 1, sizeof(u->pwd));
		}
	}

	pkg_dbg(PKG_DBG_FETCH, 1, "libfetch> connecting");

	/*
	 * Build the server list once, before entering the fetch loop. For
	 * SRV repositories this resolves the DNS SRV records (RFC 2782); for
	 * HTTP mirror repositories it fetches the mirror list. A plain
	 * repository has a single implicit server: the configured URL.
	 *
	 * Each server is given its own retry budget before we advance to the
	 * next one, so a handful of unreachable servers no longer consumes
	 * the whole budget meant for the list. The list is walked at most
	 * once: once every server has been tried we give up.
	 */
	if (repo->mirror_type == SRV &&
	    strncmp(u->scheme, "http", 4) == 0) {
		if (repo->srv == NULL && !repo->server_list_failed) {
			snprintf(zone, sizeof(zone),
			    "_%s._tcp.%s", u->scheme, u->host);
			repo->srv = dns_getsrvinfo(zone);
			if (repo->srv == NULL) {
				repo->server_list_failed = true;
				pkg_emit_error("SRV lookup failed for '%s', "
				    "falling back to %s://%s", zone, u->scheme,
				    u->host);
			}
		}
		if (repo->srv == NULL) {
			if (u->port == 0)
				u->port = strcmp(u->scheme, "https") == 0 ?
				    443 : 80;
		} else {
			srv_current = repo->srv;
		}
	} else if (repo->mirror_type == HTTP &&
	    strncmp(u->scheme, "http", 4) == 0) {
		if (u->port == 0) {
			if (strcmp(u->scheme, "https") == 0)
				u->port = 443;
			else
				u->port = 80;
		}
		snprintf(zone, sizeof(zone),
		    "%s://%s:%d", u->scheme, u->host, u->port);
		if (repo->http == NULL && !repo->server_list_failed) {
			gethttpmirrors(repo, zone, false);
			if (repo->http == NULL)
				gethttpmirrors(repo, repo->url, true);
			if (repo->http == NULL) {
				repo->server_list_failed = true;
				pkg_emit_error("Could not retrieve mirror list "
				    "from '%s', falling back to %s://%s", zone,
				    u->scheme, u->host);
			}
		}
		if (repo->http != NULL)
			http_current = repo->http;
	}

	while (repo->fh == NULL) {
		if (repo->mirror_type == SRV && srv_current != NULL) {
			strlcpy(u->host, srv_current->host, sizeof(u->host));
			u->port = srv_current->port;
		} else if (repo->mirror_type == HTTP &&
		    http_current != NULL) {
			strlcpy(u->scheme, http_current->url->scheme,
			    sizeof(u->scheme));
			strlcpy(u->host, http_current->url->host,
			    sizeof(u->host));
			snprintf(docpath, sizeof(docpath), "%s%s",
			    http_current->url->doc,
			    http_current->reldoc ? reldoc : doc);
			u->doc = docpath;
			u->port = http_current->url->port;
		}
		sb_cat(&fetchOpts, "i");
		if (repo->ip == IPV4)
			sb_cat(&fetchOpts, "4");
		else if (repo->ip == IPV6)
			sb_cat(&fetchOpts, "6");

		if (ctx.debug_level >= 4)
			sb_cat(&fetchOpts, "v");

		opts = sb_get(&fetchOpts);
		pkg_dbg(PKG_DBG_FETCH, 1,
		    "libfetch> fetching from: %s with opts \"%s\"",
		    libfetch_format_url(u, urlbuf, sizeof(urlbuf)), opts);

		repo->fh = fetchXGet(u, &st, opts);
		free(opts);
		if (repo->fh == NULL) {
			if (fetchLastErrCode == FETCH_OK) {
				retcode = EPKG_UPTODATE;
				goto out;
			}
			if (fetchLastErrCode == FETCH_ABORT) {
				retcode = EPKG_CANCEL;
				goto out;
			}
			if (fetchLastErrCode == FETCH_UNAVAIL) {
				if (!repo->silent)
					pkg_emit_error("%s: %s",
					    libfetch_format_url(u, urlbuf,
					    sizeof(urlbuf)),
					    fetchLastErrString);
				retcode = EPKG_ENOENT;
				goto out;
			}
			if (fetchLastErrCode == FETCH_NETWORK ||
			    fetchLastErrCode == FETCH_RESOLV ||
			    fetchLastErrCode == FETCH_DOWN) {
				pkg_emit_pkg_errno(EPKG_NONETWORK,
				    "libfetch_open", NULL);
			}
			--retry;
			if (retry > 0)
				continue;
			if (max_retry <= 0) {
				/* No retry budget at all, no failover. */
				break;
			}
			/*
			 * This server's retry budget is exhausted; move on to the
			 * next server in the list and give it a fresh budget.
			 */
			retry = max_retry;
			if (repo->mirror_type == SRV && srv_current != NULL) {
				srv_current = srv_current->next;
				if (srv_current != NULL)
					continue;
			} else if (repo->mirror_type == HTTP &&
			    http_current != NULL) {
				http_current = http_current->next;
				if (http_current != NULL)
					continue;
			}
			/* No more servers to try. */
			break;
		}

		/*
		 * Some servers answer 200 to a conditional request even
		 * when the file did not change.  The mtime of the response
		 * tells whether it must be downloaded again.
		 */
		if (fi->offset == 0 && ims != 0 && st.mtime != 0 &&
		    st.mtime <= ims) {
			pkg_dbg(PKG_DBG_FETCH, 1, "libfetch> %s: up to "
			    "date (mtime %ld)", u->doc, (long)ims);
			fh_close(repo);
			retcode = EPKG_UPTODATE;
			goto out;
		}
	}
	if (repo->fh == NULL) {
		if (!repo->silent)
			pkg_emit_error("%s: %s",
			    libfetch_format_url(u, urlbuf, sizeof(urlbuf)),
			    fetchLastErrString);
		retcode = EPKG_FATAL;
		goto out;
	}
	fi->size = st.size > 0 ? st.size : 0;
	fi->mtime = st.mtime;
	/*
	 * libfetch reports where the data really starts: a server may ignore
	 * the range asked for and send the whole file.
	 */
	retcode = stdio_discard(repo, fi, u->offset);
out:
	/*
	 * While a mirror is in use, u->doc aliases the on-stack docpath
	 * buffer.  Hand libfetch back its own heap pointer before freeing:
	 * every exit must go through here, because returning early with
	 * the alias in place makes fetchFreeURL() free the stack (this was
	 * a real crash with mirror_type "http" from 2.0 until 2.8.2).
	 */
	u->doc = doc;
	fetchFreeURL(u);
	return (retcode);
}

int
libfetch_fetch(struct pkg_repo *repo, int dest, struct fetch_item *fi)
{
	int ret;

	ret = stdio_fetch(repo, dest, fi);

	if (ret == EPKG_OK && ferror(repo->fh)) {
		pkg_emit_error("%s: %s", fi->url, fetchLastErrString);
		return (EPKG_FATAL);
	}
	return (ret);
}

void
libfetch_cleanup(struct pkg_repo *repo)
{
	if (repo->mirror_type == HTTP) {
		http_mirrors_free(repo->http);
		repo->http = NULL;
	} else if (repo->mirror_type == SRV) {
		struct dns_srvinfo *s, *next;
		for (s = repo->srv; s != NULL; s = next) {
			next = s->next;
			free(s);
		}
		repo->srv = NULL;
	}
	fh_close(repo);
	http_cache_flush();
}
