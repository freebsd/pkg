/*-
 * SPDX-License-Identifier: LicenseRef-scancode-bsd-unchanged
 *
 * Copyright (c) 2011-2026 Baptiste Daroussin <bapt@FreeBSD.org>
 * Copyright (c) 2011-2012 Julien Laffaye <jlaffaye@FreeBSD.org>
 * Copyright (c) 2011-2012 Marin Atanasov Nikolov <dnaeon@gmail.com>
 * Copyright (c) 2012-2015 Matthew Seaman <matthew@FreeBSD.org>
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

#include <sys/types.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/statvfs.h>

#include <archive.h>
#include <archive_entry.h>
#include <assert.h>
#include <fts.h>
#include <libgen.h>
#include <sqlite3.h>
#include <string.h>
#include <dirent.h>
#define _WITH_GETLINE
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>
#include <fcntl.h>

#include "pkg.h"
#include "private/event.h"
#include "private/utils.h"
#include "private/pkg.h"
#include "private/pkgdb.h"
#include "private/fetch.h"
#include "private/pkgsign.h"

struct sig_cert {
	char name[MAXPATHLEN];
	char *type;
	char *sig;
	int64_t siglen;
	char *cert;
	int64_t certlen;
	bool cert_allocated;
	bool trusted;
};

#define PKG_REPO_MAX_SIGNATURE_ENTRIES	8
#define PKG_REPO_MAX_SIGNATURE_SIZE	(1024 * 1024)
#define PKG_REPO_MAX_META_SIZE		(1024 * 1024)
#define PKG_REPO_MAX_TEMP_SIZE	(1024LL * 1024 * 1024)

static int
pkg_repo_get_temp_limit(int fd, int64_t *limit)
{
	struct statvfs svfs;

	if (fstatvfs(fd, &svfs) == -1 || svfs.f_frsize == 0) {
		pkg_emit_errno("fstatvfs", "repository temporary file");
		return (EPKG_FATAL);
	}
	if (svfs.f_bavail > INT64_MAX / svfs.f_frsize)
		*limit = PKG_REPO_MAX_TEMP_SIZE;
	else
		*limit = (int64_t)svfs.f_bavail * svfs.f_frsize / 2;
	if (*limit > PKG_REPO_MAX_TEMP_SIZE)
		*limit = PKG_REPO_MAX_TEMP_SIZE;
	if (*limit == 0) {
		pkg_emit_error("insufficient space for repository temporary file");
		return (EPKG_FATAL);
	}

	return (EPKG_OK);
}
int
pkg_repo_fetch_remote_tmp(struct pkg_repo *repo,
  const char *filename, const char *extension, time_t *t, int *rc, bool silent)
{
	struct fetch_item fi;
	char url[MAXPATHLEN];
	char tmp[MAXPATHLEN];
	int fd;
	int64_t max_size;
	const char *tmpdir, *dot;

	memset(&fi, 0, sizeof(struct fetch_item));

	/*
	 * XXX: here we support old naming scheme, such as filename.yaml
	 */
	dot = strrchr(filename, '.');
	if (dot != NULL) {
		snprintf(tmp, MIN(sizeof(tmp), dot - filename + 1), "%s", filename);
		snprintf(url, sizeof(url), "%s/%s.%s", pkg_repo_url(repo), tmp,
				extension);
	}
	else {
		snprintf(url, sizeof(url), "%s/%s.%s", pkg_repo_url(repo), filename,
				extension);
	}

	tmpdir = getenv("TMPDIR");
	if (tmpdir == NULL)
		tmpdir = "/tmp";
	pkg_mkdirs(tmpdir);
	snprintf(tmp, sizeof(tmp), "%s/%s.%s.XXXXXX", tmpdir, filename, extension);

	fd = mkstemp(tmp);
	if (fd == -1) {
		pkg_emit_error("Could not create temporary file %s, "
		    "aborting update.\n", tmp);
		*rc = EPKG_FATAL;
		return (-1);
	}
	(void)unlink(tmp);
	if (pkg_repo_get_temp_limit(fd, &max_size) != EPKG_OK) {
		close(fd);
		*rc = EPKG_FATAL;
		return (-1);
	}
	fi.max_size = max_size;
	if (STREQ(filename, "meta") && STREQ(extension, "conf") &&
	    fi.max_size > PKG_REPO_MAX_META_SIZE)
		fi.max_size = PKG_REPO_MAX_META_SIZE;

	fi.url = url;
	fi.mtime = *t;
	if ((*rc = pkg_fetch_file_to_fd(repo, fd, &fi, silent)) != EPKG_OK) {
		close(fd);
		fd = -1;
	}
	if (fd != -1)
		*t = fi.mtime;

	return (fd);
}

static bool
pkg_repo_check_fingerprint(struct pkg_repo *repo, hash_t *sc, bool fatal)
{
	char *hash;
	int nbgood = 0;
	struct sig_cert *s = NULL;
	struct pkg_repo_meta_key *mk = NULL;

	if (hash_count(sc) == 0) {
		if (fatal)
			pkg_emit_error("No signature found");
		return (false);
	}

	/* load fingerprints */
	if (repo->trusted_fp == NULL) {
		if (pkg_repo_load_fingerprints(repo) != EPKG_OK)
			return (false);
	}

	hash_foreach(sc, it) {
		s = (struct sig_cert *) it.value;
		if (s->sig != NULL && s->cert == NULL) {
			/*
			 * We may want to check meta
			 */
			if (repo->meta != NULL && repo->meta->keys != NULL) {
				mk = hash_get_value(repo->meta->keys, s->name);
			}

			if (mk != NULL && mk->pubkey != NULL) {
				s->cert = mk->pubkey;
				s->certlen = strlen(mk->pubkey);
			}
			else {
				if (fatal)
					pkg_emit_error("No key with name %s has been found", s->name);
				return (false);
			}
		}
		else if (s->sig == NULL) {
			if (fatal)
				pkg_emit_error("No signature with name %s has been found", s->name);
			return (false);
		}

		s->trusted = false;
		/* Somewhat ghetto way to check both SHA256 and SHA512 */
		hash = pkg_checksum_data(s->cert, s->certlen,
		    PKG_HASH_TYPE_SHA256_HEX);
		if (hash_get(repo->revoked_fp, hash) != NULL) {
			pkg_debug(1, "Fingerprint '%s' has been revoked", hash);
			if (fatal)
				pkg_emit_error("At least one of the "
					"certificates has been revoked");

			free(hash);
			return (false);
		}

		if (hash_get(repo->trusted_fp, hash) != NULL) {
			nbgood++;
			s->trusted = true;
			pkg_debug(1, "Fingerprint '%s' is trusted", hash);
		}
		free(hash);

		hash = pkg_checksum_data(s->cert, s->certlen,
		    PKG_HASH_TYPE_SHA512_HEX);
		if (hash_get(repo->revoked_fp, hash) != NULL) {
			pkg_debug(1, "Fingerprint '%s' has been revoked", hash);
			if (fatal)
				pkg_emit_error("At least one of the "
					"certificates has been revoked");

			free(hash);
			return (false);
		}

		if (hash_get(repo->trusted_fp, hash) != NULL) {
			nbgood++;
			s->trusted = true;
			pkg_debug(1, "Fingerprint '%s' is trusted", hash);
		}
		free(hash);
	}

	if (nbgood == 0) {
		if (fatal)
			pkg_emit_error("No trusted public keys found");

		return (false);
	}

	return (true);
}

static void
pkg_repo_signatures_free(hash_t *sc)
{
	struct sig_cert *s;

	if (sc == NULL)
		return;
	hash_foreach(sc, it) {
		s = (struct sig_cert *)it.value;
		free(s->sig);
		free(s->type);
		if (s->cert_allocated)
			free(s->cert);
		free(s);
	}
	hash_destroy(sc);
}


struct pkg_extract_cbdata {
	int afd;
	int tfd;
	const char *fname;
	const char *signame;
	int64_t max_extracted_size;
	bool space_limited;
	bool need_sig;
	bool optional;
	bool extracted;
};

static int
pkg_repo_extract_member(struct archive *a, struct archive_entry *ae,
    struct pkg_extract_cbdata *cb)
{
	int64_t entry_size;

	if (cb->extracted) {
		pkg_emit_error("duplicate repository archive entry: %s", cb->fname);
		return (EPKG_FATAL);
	}
	entry_size = archive_entry_size(ae);
	if (entry_size < 0 || entry_size > cb->max_extracted_size) {
		if (entry_size > 0 && cb->space_limited)
			pkg_emit_error("not enough space for the repository "
			    "archive entry %s: %jd bytes needed, %jd usable "
			    "in the temporary directory", cb->fname,
			    (intmax_t)entry_size,
			    (intmax_t)cb->max_extracted_size);
		else
			pkg_emit_error("repository archive entry is too large: %s",
			    cb->fname);
		return (EPKG_FATAL);
	}
	if (archive_read_data_into_fd(a, cb->tfd) != 0) {
		pkg_emit_error("Error extracting the archive: '%s'",
		    archive_error_string(a));
		return (EPKG_FATAL);
	}
	cb->extracted = true;
	return (EPKG_OK);
}

#define	PKGSIGN_DEFAULT_IMPL	"rsa"

static int
pkg_repo_write_sig_from_archive(struct archive *a, int fd, size_t siglen)
{
	char *sig;

	sig = xmalloc(siglen);
	if (archive_read_data(a, sig, siglen) == -1) {
		pkg_emit_errno("pkg_repo_meta_extract_signature",
		    "archive_read_data failed");
		free(sig);
		return (EPKG_FATAL);
	}
	if (write(fd, sig, siglen) == -1) {
		pkg_emit_errno("pkg_repo_meta_extract_signature",
		    "write failed");
		free(sig);
		return (EPKG_FATAL);
	}
	free(sig);
	return (EPKG_OK);
}

static int
pkg_repo_meta_extract_signature_pubkey(int fd, void *ud)
{
	struct archive *a = NULL;
	struct archive_entry *ae = NULL;
	struct pkg_extract_cbdata *cb = ud;
	int siglen;
	int64_t entry_size;
	int rc = EPKG_FATAL;

	pkg_debug(1, "PkgRepo: extracting signature of repo in a sandbox");

	a = archive_read_new();
	archive_read_support_filter_all(a);
	archive_read_support_format_tar(a);
	archive_read_support_format_cpio(a);

	archive_read_open_fd(a, cb->afd, 4096);

	while (archive_read_next_header(a, &ae) == ARCHIVE_OK) {
		if (cb->need_sig &&
		    STREQ(archive_entry_pathname(ae), cb->signame)) {
			entry_size = archive_entry_size(ae);
			if (entry_size <= 0 || entry_size > PKG_REPO_MAX_SIGNATURE_SIZE) {
				pkg_emit_error("invalid repository signature entry size");
				break;
			}
			siglen = entry_size;
			rc = pkg_repo_write_sig_from_archive(a, fd, siglen);
			if (rc != EPKG_OK)
				break;
		}
		else if (STREQ(archive_entry_pathname(ae), cb->fname)) {
			if ((rc = pkg_repo_extract_member(a, ae, cb)) != EPKG_OK)
				break;
			if (!cb->need_sig) {
				rc = EPKG_OK;
			}
		}
	}

	close(cb->tfd);
	archive_read_close(a);
	archive_read_free(a);
	return (rc);
}
/*
 * We use here the following format:
 * <type(0|1)><namelen(int)><name><sigtypelen(int)><sigtype><datalen(int)><data>
 */
static int
pkg_repo_meta_extract_signature_fingerprints(int fd, void *ud)
{
	struct archive *a = NULL;
	struct archive_entry *ae = NULL;
	struct pkg_extract_cbdata *cb = ud;
	const char *type;
	int siglen, keylen, typelen;
	int signature_entries = 0;
	int64_t entry_size;
	uint8_t *sig, *sigdata;
	int rc = EPKG_FATAL;
	char key[MAXPATHLEN], t;
	struct iovec iov[7];

	pkg_debug(1, "PkgRepo: extracting signature of repo in a sandbox");

	a = archive_read_new();
	archive_read_support_filter_all(a);
	archive_read_support_format_tar(a);
	archive_read_support_format_cpio(a);

	archive_read_open_fd(a, cb->afd, 4096);

	while (archive_read_next_header(a, &ae) == ARCHIVE_OK) {
		if (str_ends_with(archive_entry_pathname(ae), ".sig") ||
		    str_ends_with(archive_entry_pathname(ae), ".pub")) {
			if (++signature_entries > PKG_REPO_MAX_SIGNATURE_ENTRIES) {
				pkg_emit_error("too many repository signature entries");
				return (EPKG_FATAL);
			}
			entry_size = archive_entry_size(ae);
			if (entry_size <= 0 || entry_size > PKG_REPO_MAX_SIGNATURE_SIZE) {
				pkg_emit_error("invalid repository signature entry size");
				return (EPKG_FATAL);
			}
			t = str_ends_with(archive_entry_pathname(ae), ".sig") ? 0 : 1;
			snprintf(key, sizeof(key), "%.*s",
					(int) strlen(archive_entry_pathname(ae)) - 4,
					archive_entry_pathname(ae));
			type = NULL;
			siglen = entry_size;
			sigdata = sig = xmalloc(siglen);
			if (archive_read_data(a, sig, siglen) != siglen) {
				pkg_emit_errno("pkg_repo_meta_extract_signature",
						"archive_read_data failed");
				free(sig);
				return (EPKG_FATAL);
			}
			if (strncmp(sig, PKGSIGN_HEAD, strlen(PKGSIGN_HEAD)) == 0) {
				type = sig + strlen(PKGSIGN_HEAD);
				sigdata = memchr(type, '$', siglen - ((uint8_t *)type - sig));
				if (sigdata != NULL) {
					*sigdata++ = '\0';
					siglen -= sigdata - sig;
				} else {
					/* Malformed, proceed as if no header at all. */
					sigdata = sig;
					type = NULL;
				}
			}

			if (type == NULL)
				type = "rsa";
			typelen = strlen(type);
			keylen = strlen(key);
			iov[0].iov_base = &t;
			iov[0].iov_len = sizeof(t);
			iov[1].iov_base = &keylen;
			iov[1].iov_len = sizeof(keylen);
			iov[2].iov_base = key;
			iov[2].iov_len = keylen;
			iov[3].iov_base = &typelen;
			iov[3].iov_len = sizeof(typelen);
			iov[4].iov_base = __DECONST(void *, type);
			iov[4].iov_len = typelen;
			iov[5].iov_base = &siglen;
			iov[5].iov_len = sizeof(siglen);
			iov[6].iov_base = sigdata;
			iov[6].iov_len = siglen;
			if (writev(fd, iov, NELEM(iov)) == -1) {
				pkg_emit_errno("pkg_repo_meta_extract_signature",
						"writev failed");
				free(sig);
				return (EPKG_FATAL);
			}
			free(sig);
			rc = EPKG_OK;
		}
		else {
			if (STREQ(archive_entry_pathname(ae), cb->fname)) {
				if ((rc = pkg_repo_extract_member(a, ae, cb)) != EPKG_OK)
					break;
			}
		}
	}
	close(cb->tfd);
	archive_read_close(a);
	archive_read_free(a);
	return (rc);
}

static int
pkg_repo_parse_sigkeys(const char *in, int inlen, hash_t **sc)
{
	const char *p = in, *end = in + inlen;
	int rc = EPKG_OK;
	enum {
		fp_parse_type,
		fp_parse_flen,
		fp_parse_file,
		fp_parse_sigtypelen,
		fp_parse_sigtype,
		fp_parse_siglen,
		fp_parse_sig
	} state = fp_parse_type;
	char type = 0;
	unsigned char *sig;
	int len = 0, sigtypelen = 0, tlen;
	struct sig_cert *s = NULL;
	bool new = false;

	while (p < end) {
		switch (state) {
		case fp_parse_type:
			type = *p;
			if (type != 0 && type != 1) {
				/* Invalid type */
				pkg_emit_error("%d is not a valid type for signature_fingerprints"
						" output", type);
				return (EPKG_FATAL);
			}
			state = fp_parse_flen;
			s = NULL;
			p ++;
			break;
		case fp_parse_flen:
			if (end - p < sizeof (int)) {
				pkg_emit_error("truncated reply for signature_fingerprints"
						" output");
				return (EPKG_FATAL);
			}
			memcpy(&len, p, sizeof(int));
			state = fp_parse_file;
			p += sizeof(int);
			s = NULL;
			break;
		case fp_parse_file:
			if (end - p < len || len <= 0) {
				pkg_emit_error("truncated reply for signature_fingerprints"
						" output, wanted %d bytes", len);
				return (EPKG_FATAL);
			}
			else if (len >= MAXPATHLEN) {
				pkg_emit_error("filename is incorrect for signature_fingerprints"
						" output: %d, wanted 5..%d bytes", type, len);
				free(s);
				return (EPKG_FATAL);
			}
			char *k = xstrndup(p, len);
			s = hash_get_value(*sc, k);
			free(k);
			if ( s == NULL) {
				s = xcalloc(1, sizeof(struct sig_cert));
				tlen = MIN(len, sizeof(s->name) - 1);
				memcpy(s->name, p, tlen);
				s->name[tlen] = '\0';
				new = true;
			} else {
				new = false;
			}
			state = fp_parse_sigtypelen;
			p += len;
			break;
		case fp_parse_sigtypelen:
			if (end - p < sizeof (int)) {
				pkg_emit_error("truncated reply for signature_fingerprints"
						" output");
				return (EPKG_FATAL);
			}
			memcpy(&sigtypelen, p, sizeof(int));
			state = fp_parse_sigtype;
			p += sizeof(int);
			break;
		case fp_parse_sigtype:
			if (s == NULL) {
				pkg_emit_error("fatal state machine failure at pkg_repo_parse_sigkeys");
				return (EPKG_FATAL);
			}
			if (end - p < sigtypelen || sigtypelen <= 0) {
				pkg_emit_error("truncated reply for signature_fingerprints"
						" output, wanted %d bytes", sigtypelen);
				return (EPKG_FATAL);
			}
			s->type = xstrndup(p, sigtypelen);
			state = fp_parse_siglen;
			p += sigtypelen;
			break;
		case fp_parse_siglen:
			if (s == NULL) {
				pkg_emit_error("fatal state machine failure at pkg_repo_parse_sigkeys");
				return (EPKG_FATAL);
			}
			if (end - p < sizeof (int)) {
				pkg_emit_error("truncated reply for signature_fingerprints"
						" output");
				free(s);
				return (EPKG_FATAL);
			}
			memcpy(&len, p, sizeof(int));
			state = fp_parse_sig;
			p += sizeof(int);
			break;
		case fp_parse_sig:
			if (s == NULL) {
				pkg_emit_error("fatal state machine failure at pkg_repo_parse_sigkeys");
				return (EPKG_FATAL);
			}
			if (end - p < len || len <= 0) {
				pkg_emit_error("truncated reply for signature_fingerprints"
						" output, wanted %d bytes", len);
				free(s);
				return (EPKG_FATAL);
			}
			sig = xmalloc(len);
			memcpy(sig, p, len);
			if (type == 0) {
				s->sig = sig;
				s->siglen = len;
			}
			else {
				s->cert = sig;
				s->certlen = len;
				s->cert_allocated = true;
			}
			state = fp_parse_type;
			p += len;

			if (new)
				hash_safe_add(*sc, s->name, s, NULL);

			break;
		}
	}

	return (rc);
}

static int
pkg_repo_archive_extract_archive(int fd, const char *file,
    struct pkg_repo *repo, int dest_fd,
    hash_t **signatures, bool optional, const char *signame)
{
	hash_t *sc = NULL;
	struct sig_cert *s;
	struct pkg_extract_cbdata cbdata;
	char *sig = NULL;
	int64_t siglen = 0;


	pkg_debug(1, "PkgRepo: extracting %s of repo %s", file, pkg_repo_name(repo));

	/* Seek to the begin of file */
	(void)lseek(fd, 0, SEEK_SET);

	cbdata.afd = fd;
	cbdata.fname = file;
	cbdata.signame = signame != NULL ? signame : "signature";
	cbdata.tfd = dest_fd;
	cbdata.optional = optional;
	cbdata.extracted = false;
	if (pkg_repo_get_temp_limit(dest_fd, &cbdata.max_extracted_size) != EPKG_OK)
		return (EPKG_FATAL);
	/*
	 * Unless the cap applies, the limit comes from the free space of the
	 * destination: report a space problem rather than an oversized entry.
	 */
	cbdata.space_limited =
	    cbdata.max_extracted_size < PKG_REPO_MAX_TEMP_SIZE;
	if (STREQ(file, "meta") &&
	    cbdata.max_extracted_size > PKG_REPO_MAX_META_SIZE)
		cbdata.max_extracted_size = PKG_REPO_MAX_META_SIZE;

	if (pkg_repo_signature_type(repo) == SIG_PUBKEY) {
		cbdata.need_sig = true;
		if (pkg_emit_sandbox_get_string(pkg_repo_meta_extract_signature_pubkey,
				&cbdata, (char **)&sig, &siglen) == EPKG_OK && sig != NULL) {
			s = xcalloc(1, sizeof(struct sig_cert));
			if (strncmp(sig, PKGSIGN_HEAD, strlen(PKGSIGN_HEAD)) == 0) {
				char *sigtype, *sigstart;

				sigtype = sig + strlen(PKGSIGN_HEAD);
				sigstart = memchr(sigtype, '$', siglen - (sigtype - sig));
				if (sigstart != NULL) {
					s->type = xstrndup(sigtype, sigstart - sigtype);
					siglen -= (sigstart + 1) - sig;
					memmove(sig, sigstart + 1, siglen);
				}
			}
			if (s->type == NULL)
				s->type = xstrdup("rsa");
			s->sig = sig;
			s->siglen = siglen;
			strlcpy(s->name, cbdata.signame, sizeof(s->name));
			hash_safe_add(sc, s->name, s, NULL);
		}
	}
	else if (pkg_repo_signature_type(repo) == SIG_FINGERPRINT) {
		if (pkg_emit_sandbox_get_string(pkg_repo_meta_extract_signature_fingerprints,
				&cbdata, (char **)&sig, &siglen) == EPKG_OK && sig != NULL &&
				siglen > 0) {
			if (pkg_repo_parse_sigkeys(sig, siglen, &sc) == EPKG_FATAL) {
				return (EPKG_FATAL);
			}
			free(sig);
			if (!pkg_repo_check_fingerprint(repo, sc, true)) {
				return (EPKG_FATAL);
			}
		}
		else if (!cbdata.optional) {
			pkg_emit_error("No signature found");
			return (EPKG_FATAL);
		}
	}
	else {
		cbdata.need_sig = false;
		if (pkg_emit_sandbox_get_string(pkg_repo_meta_extract_signature_pubkey,
			&cbdata, (char **)&sig, &siglen) == EPKG_OK) {
			free(sig);
		}
		else if (!cbdata.optional) {
			pkg_emit_error("Repo extraction failed");
			return (EPKG_FATAL);
		}
	}
	(void)lseek(fd, 0, SEEK_SET);
	if (dest_fd != -1)
		(void)lseek(dest_fd, 0, SEEK_SET);

	if (signatures != NULL)
		*signatures = sc;
	else
		pkg_repo_signatures_free(sc);

	return EPKG_OK;
}

/*
 * Check the signatures collected from a repository archive against the
 * content they are supposed to cover.  The signature covering the content
 * is looked up by name first, so that an archive holding several signed
 * contents does not try the signatures of one against another.
 */
static int
pkg_repo_signatures_verify(struct pkg_repo *repo, hash_t *sc, int fd,
    const char *member, const char *signame)
{
	struct sig_cert *s;
	const struct pkgsign_ctx *sctx;
	const char *rkey, *key;
	signature_t sigtype;
	hash_it it;
	int ret;

	ret = EPKG_OK;
	sctx = NULL;
	sigtype = pkg_repo_signature_type(repo);
	key = sigtype == SIG_PUBKEY ? signame : member;

	if (sigtype == SIG_PUBKEY) {
		rkey = pkg_repo_key(repo);
		if (rkey == NULL) {
			pkg_emit_error("No PUBKEY defined. Removing "
			    "repository.");
			ret = EPKG_FATAL;
			goto cleanup;
		}
		if (sc == NULL) {
			pkg_emit_error("No signature found in the repository.  "
					"Can not validate against %s key.", rkey);
			ret = EPKG_FATAL;
			goto cleanup;
		}
		s = key != NULL ? hash_get_value(sc, key) : NULL;
		if (s == NULL) {
			it = hash_iterator(sc);
			hash_next(&it); /* check that there is content is already above */
			s = (struct sig_cert *)it.value;
		}

		ret = pkgsign_new_verify(s->type, &sctx);
		if (ret != EPKG_OK) {
			pkg_emit_error("'%s' signer not found", s->type);
			goto cleanup;
		}

		/*
		 * Note that pkgsign_verify is not the same method or use-case
		 * as pkgsign_verify_cert.
		 *
		 * The primary difference is that pkgsign_verify takes a file
		 * to load the pubkey from, while pkgsign_verify_cert expects
		 * that the key will simply be passed in for it to verify
		 * against.
		 *
		 * Some versions of pkgsign_verify were also suboptimal, in the
		 * sense that they signed the hex encoding of a SHA256 checksum
		 * over the repo rather than raw.  This required some kludges
		 * to work with, but future pkgsign_verify implementations
		 * should not follow in its path.
		 */
		ret = pkgsign_verify(sctx, rkey, s->sig, s->siglen, fd);
		if (ret != EPKG_OK) {
			pkg_emit_error("Invalid signature, "
					"removing repository.");
			goto cleanup;
		}

		pkg_debug(1, "Signature verified with key '%s'", rkey);
	}
	else if (sigtype == SIG_FINGERPRINT) {
		const char *signer_name = NULL;

		s = key != NULL ? hash_get_value(sc, key) : NULL;
		if (s != NULL) {
			ret = pkgsign_new_verify(s->type, &sctx);
			if (ret != EPKG_OK) {
				pkg_emit_error("'%s' signer not found", s->type);
				goto cleanup;
			}
			ret = pkgsign_verify_cert(sctx, s->cert, s->certlen,
			    s->sig, s->siglen, fd);
			if (ret == EPKG_OK && s->trusted) {
				pkg_debug(1, "Signature verified with trusted fingerprint");
				goto cleanup;
			}
			pkg_emit_error("No trusted certificate has been used "
			    "to sign the repository");
			ret = EPKG_FATAL;
			goto cleanup;
		}

		hash_foreach(sc, it) {
			s = (struct sig_cert *)it.value;

			/*
			 * Each signature may use a different signer, so we'll potentially
			 * grab a new context for each one.  This is cheaper than it sounds,
			 * verifying contexts are stashed in a hash_t for re-use.
			 */
			if (sctx == NULL || !STREQ(s->type, signer_name)) {
				ret = pkgsign_new_verify(s->type, &sctx);
				if (ret != EPKG_OK) {
					pkg_emit_error("'%s' signer not found", s->type);
					goto cleanup;
				}

				signer_name = pkgsign_impl_name(sctx);
			}

			ret = pkgsign_verify_cert(sctx, s->cert, s->certlen, s->sig,
			     s->siglen, fd);
			if (ret == EPKG_OK && s->trusted) {
				pkg_debug(1, "Signature verified with trusted fingerprint");
				break;
			}
			ret = EPKG_FATAL;
		}
		if (ret != EPKG_OK) {
			pkg_emit_error("No trusted certificate has been used "
			    "to sign the repository");
			goto cleanup;
		}
	}

cleanup:
	return (ret);
}

static int
pkg_repo_archive_extract_check_archive(int fd, const char *file,
    struct pkg_repo *repo, int dest_fd)
{
	hash_t *sc = NULL;
	int ret;

	if (pkg_repo_archive_extract_archive(fd, file, repo, dest_fd, &sc,
	    false, NULL) != EPKG_OK)
		return (EPKG_FATAL);

	ret = pkg_repo_signatures_verify(repo, sc, dest_fd, file, NULL);
	pkg_repo_signatures_free(sc);

	return (ret);
}

static int
pkg_repo_fetch_extract_to_fd(struct pkg_repo *repo, struct pkg_repo_content *prc,
    const char *name, int *out_fd, off_t *out_len)
{
	int fd;
	const char *tmpdir;
	char tmp[MAXPATHLEN];
	struct stat st;
	time_t mtime;
	int rc = EPKG_OK;

	/*
	 * The mtime of the archive is only recorded once it has been verified:
	 * the caller falls back to another archive when this one is invalid,
	 * which would otherwise be found up to date, as the archives of a
	 * repository share their mtime.
	 */
	mtime = prc->mtime;
	fd = pkg_repo_fetch_remote_tmp(repo, name, "pkg", &mtime, &rc, false);
	if (fd == -1) {
		if (rc == EPKG_UPTODATE)
			return (rc);
		fd = pkg_repo_fetch_remote_tmp(repo, name,
		    packing_format_to_string(repo->meta->packing_format), &mtime, &rc, false);
		if (fd == -1)
			return (EPKG_FATAL);
	}

	tmpdir = getenv("TMPDIR");
	if (tmpdir == NULL)
		tmpdir = "/tmp";
	snprintf(tmp, sizeof(tmp), "%s/%s.XXXXXX", tmpdir, name);
	*out_fd = mkstemp(tmp);
	if (*out_fd == -1) {
		pkg_emit_error("Could not create temporary file %s, "
		    "aborting update.\n", tmp);
		close(fd);
		return (EPKG_FATAL);
	}

	unlink(tmp);
	if (pkg_repo_archive_extract_check_archive(fd, name, repo, *out_fd) != EPKG_OK) {
		close(*out_fd);
		close(fd);
		return (EPKG_FATAL);
	}

	close(fd);
	if (fstat(*out_fd, &st) == -1) {
		close(*out_fd);
		return (EPKG_FATAL);
	}

	prc->mtime = mtime;
	if (out_len != NULL)
		*out_len = st.st_size;

	return (EPKG_OK);
}

int
pkg_repo_fetch_data_fd(struct pkg_repo *repo, struct pkg_repo_content *prc)
{
	return (pkg_repo_fetch_extract_to_fd(repo, prc, repo->meta->data,
	    &prc->data_fd, NULL));
}

int
pkg_repo_fetch_remote_extract_fd(struct pkg_repo *repo, struct pkg_repo_content *prc)
{
	return (pkg_repo_fetch_extract_to_fd(repo, prc, repo->meta->manifests,
	    &prc->manifest_fd, &prc->manifest_len));
}

/*
 * Extract the listing shipped already compressed, along with the signature
 * covering it.  Repositories which do not ship it, or which do not sign it,
 * are handled by the caller.
 */
static int
pkg_repo_fetch_filesdb(struct pkg_repo *repo, int fd, int *out_fd)
{
	struct stat st;
	char tmp[MAXPATHLEN];
	const char *tmpdir;
	hash_t *sc = NULL;
	int zfd;
	int ret;

	tmpdir = getenv("TMPDIR");
	if (tmpdir == NULL)
		tmpdir = "/tmp";
	snprintf(tmp, sizeof(tmp), "%s/%s.XXXXXX", tmpdir, repo->meta->filesdb);
	zfd = mkstemp(tmp);
	if (zfd == -1)
		return (EPKG_FATAL);
	unlink(tmp);

	/*
	 * The packed listing is signed on its own, under the name of the
	 * member it covers, so that it can be used without unpacking it.
	 */
	if (pkg_repo_archive_extract_archive(fd, repo->meta->filesdb, repo,
	    zfd, &sc, true, "signature.db") != EPKG_OK)
		ret = EPKG_FATAL;
	else if (fstat(zfd, &st) == -1 || st.st_size == 0)
		ret = EPKG_FATAL;
	else if (pkg_repo_signature_type(repo) == SIG_NONE)
		ret = EPKG_OK;
	else if (sc == NULL)
		ret = EPKG_FATAL;
	else
		ret = pkg_repo_signatures_verify(repo, sc, zfd, repo->meta->filesdb,
		    "signature.db");
	pkg_repo_signatures_free(sc);

	if (ret != EPKG_OK) {
		close(zfd);
		return (EPKG_FATAL);
	}

	*out_fd = zfd;

	return (EPKG_OK);
}

static int
pkg_repo_fetch_filelist_fd(struct pkg_repo *repo, struct pkg_repo_content *prc)
{
	int fd;
	int rc = EPKG_OK;

	prc->filesdb_fd = -1;

	/* Try to fetch the file listing silently, it is optional */
	fd = pkg_repo_fetch_remote_tmp(repo, repo->meta->filesdb_archive, "pkg",
	    &prc->filemtime, &rc, true);
	if (fd == -1) {
		if (rc == EPKG_UPTODATE)
			return (rc);
		fd = pkg_repo_fetch_remote_tmp(repo, repo->meta->filesdb_archive,
		    packing_format_to_string(repo->meta->packing_format),
		    &prc->filemtime, &rc, true);
		if (fd == -1)
			return (EPKG_FATAL);
	}

	if (pkg_repo_fetch_filesdb(repo, fd, &prc->filesdb_fd) !=
	    EPKG_OK) {
		close(fd);
		prc->filesdb_fd = -1;
		return (EPKG_FATAL);
	}
	close(fd);

	return (EPKG_OK);
}

static int
pkg_repo_store_fd(int in_fd, int out_fd)
{
	char buf[65536];
	ssize_t n, w;

	(void)lseek(in_fd, 0, SEEK_SET);
	for (;;) {
		n = read(in_fd, buf, sizeof(buf));
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return (EPKG_FATAL);
		}
		if (n == 0)
			break;
		for (w = 0; w < n; ) {
			ssize_t put = write(out_fd, buf + w, (size_t)(n - w));
			if (put <= 0) {
				if (put < 0 && errno == EINTR)
					continue;
				return (EPKG_FATAL);
			}
			w += put;
		}
	}

	return (EPKG_OK);
}

/*
 * Fetch the archive holding the packed listing, verify its signature
 * (via sandbox), then store the compressed file listing as "files"
 * in the repo directory.  Repositories may ship the listing already
 * compressed, which saves the clients from compressing it again.
 */
int
pkg_repo_save_filelist(struct pkg_repo *repo, time_t orig_mtime)
{
	struct pkg_repo_content prc = { 0 };
	int outfd;
	int rc;

	prc.filemtime = orig_mtime;
	prc.filesdb_fd = -1;

	/* A repository which has no packed listing is simply not asked */
	if (repo->meta->filesdb == NULL || repo->meta->filesdb_archive == NULL)
		return (EPKG_FATAL);

	if (repo->dfd == -1 && pkg_repo_open(repo) == EPKG_FATAL)
		return (EPKG_FATAL);

	/* Without a local listing there is nothing to be up to date with */
	if (faccessat(repo->dfd, "files.db", F_OK, 0) == -1)
		prc.filemtime = 0;

	/* Fetch the packed listing, verify its signature, extract it */
	rc = pkg_repo_fetch_filelist_fd(repo, &prc);
	if (rc != EPKG_OK)
		return (rc);

	outfd = openat(repo->dfd, "files.db",
	    O_CREAT|O_TRUNC|O_WRONLY|O_CLOEXEC, 0644);
	if (outfd == -1) {
		rc = EPKG_FATAL;
		goto cleanup;
	}

	rc = pkg_repo_store_fd(prc.filesdb_fd, outfd);
	close(outfd);

	if (rc != EPKG_OK)
		(void)unlinkat(repo->dfd, "files.db", 0);

cleanup:
	if (prc.filesdb_fd != -1)
		close(prc.filesdb_fd);

	return (rc);
}

struct pkg_repo_check_cbdata {
	unsigned char *map;
	size_t len;
	const char *name;
};

static int
pkg_repo_meta_extract_pubkey(int fd, void *ud)
{
	struct pkg_repo_check_cbdata *cbdata = ud;
	struct ucl_parser *parser;
	ucl_object_t *top;
	const ucl_object_t *obj, *cur, *elt;
	ucl_object_iter_t iter = NULL;
	struct iovec iov[2];
	int rc = EPKG_OK;
	int64_t res_len = 0;

	parser = ucl_parser_new(UCL_PARSER_NO_FILEVARS);
	if (!ucl_parser_add_chunk(parser, cbdata->map, cbdata->len)) {
		pkg_emit_error("cannot parse repository meta from %s",
				ucl_parser_get_error(parser));
		ucl_parser_free(parser);
		return (EPKG_FATAL);
	}

	top = ucl_parser_get_object(parser);
	ucl_parser_free(parser);

	/* Now search for the required key */
	obj = ucl_object_find_key(top, "cert");
	if (obj == NULL) {
		pkg_emit_error("cannot find key for signature %s in meta",
				cbdata->name);
		ucl_object_unref(top);
		return (EPKG_FATAL);
	}
	while((cur = ucl_iterate_object(obj, &iter, false)) != NULL) {
		elt = ucl_object_find_key(cur, "name");
		if (elt == NULL || elt->type != UCL_STRING)
			continue;
		if (!STREQ(ucl_object_tostring(elt), cbdata->name))
			continue;
		elt = ucl_object_find_key(cur, "data");
		if (elt == NULL || elt->type != UCL_STRING)
			continue;

		/* +1 to include \0 at the end */
		res_len = elt->len + 1;
		iov[0].iov_base = (void *)ucl_object_tostring(elt);
		iov[0].iov_len = res_len;
		if (writev(fd, iov, 1) == -1) {
			pkg_emit_errno("pkg_repo_meta_extract_pubkey",
					"writev error");
			rc = EPKG_FATAL;
			break;
		}
	}

	ucl_object_unref(top);

	return (rc);
}

int
pkg_repo_open(struct pkg_repo *repo)
{
	int reposfd;

	if (repo->dfd != -1)
		return (EPKG_OK);

	reposfd = pkg_get_reposdirfd();
	if (reposfd == -1)
		return (EPKG_FATAL);

	repo->dfd = openat(reposfd, repo->name, O_DIRECTORY|O_CLOEXEC);
	if (repo->dfd == -1) {
		if (mkdirat(reposfd, repo->name, 0755) == -1)
			return (EPKG_FATAL);

		repo->dfd = openat(reposfd, repo->name, O_DIRECTORY|O_CLOEXEC);
		if (repo->dfd == -1)
			return (EPKG_FATAL);
	}

	return (EPKG_OK);
}

/* Whether the local meta of the repository can be loaded */
static bool
pkg_repo_meta_local_valid(struct pkg_repo *repo)
{
	struct pkg_repo_meta *meta;
	int fd;
	bool valid;

	if ((fd = openat(repo->dfd, "meta", O_RDONLY|O_CLOEXEC)) == -1)
		return (false);
	valid = (pkg_repo_meta_load(fd, &meta) == EPKG_OK);
	close(fd);
	if (valid)
		pkg_repo_meta_free(meta);

	return (valid);
}

int
pkg_repo_fetch_meta(struct pkg_repo *repo, time_t *t)
{
	struct pkg_repo_meta *nmeta;
	const struct pkgsign_ctx *sctx;
	struct stat st;
	unsigned char *map = NULL;
	int remotefd = -1, localfd = -1;
	int rc = EPKG_OK, ret;
	hash_t *sc = NULL;
	struct sig_cert *s;
	struct pkg_repo_check_cbdata cbdata;
	bool keep_local = false;

	sctx = NULL;
	if (repo->dfd == -1) {
		if (pkg_repo_open(repo) == EPKG_FATAL)
			return (EPKG_FATAL);
	}
	remotefd = pkg_repo_fetch_remote_tmp(repo, "meta", "conf", t, &rc, true);
	if (remotefd != -1) {
		/*
		 * Only replace the local meta once the new one is known to be
		 * valid: until then, the previous one is kept if it is valid.
		 */
		if ((rc = pkg_repo_meta_load(remotefd, &nmeta)) != EPKG_OK) {
			keep_local = pkg_repo_meta_local_valid(repo);
			goto cleanup;
		}
		localfd = openat(repo->dfd, "meta",
		    O_RDWR|O_CREAT|O_TRUNC|O_CLOEXEC, 0644);
		if (localfd == -1) {
			pkg_emit_errno("openat", "meta");
			pkg_repo_meta_free(nmeta);
			rc = EPKG_FATAL;
			goto cleanup;
		}
		if (pkg_repo_meta_dump_fd(nmeta, localfd) != EPKG_OK) {
			pkg_repo_meta_free(nmeta);
			rc = EPKG_FATAL;
			goto cleanup;
		}
		goto set_meta;
	} else if (rc == EPKG_UPTODATE) {
		return (EPKG_UPTODATE);
	}

	/* TODO: remove this backward compatibility some day */
	remotefd = pkg_repo_fetch_remote_tmp(repo, "meta", "txz", t, &rc, false);
	if (remotefd == -1)
		return (rc);

	localfd = openat(repo->dfd, "meta", O_RDWR|O_CREAT|O_TRUNC|O_CLOEXEC,
	    0644);
	if (localfd == -1) {
		pkg_emit_errno("openat", "meta");
		rc = EPKG_FATAL;
		goto cleanup;
	}

	if (pkg_repo_signature_type(repo) == SIG_PUBKEY) {
		if ((rc = pkg_repo_archive_extract_check_archive(remotefd,
		    "meta", repo, localfd)) != EPKG_OK)
			goto cleanup;
		goto load_meta;
	}

	/*
	 * For fingerprints we cannot just load pubkeys as they could be in metafile itself
	 * To do it, we parse meta in sandbox and for each unloaded pubkey we try to return
	 * a corresponding key from meta file.
	 */

	if ((rc = pkg_repo_archive_extract_archive(remotefd, "meta", repo,
	    localfd, &sc, false, NULL)) != EPKG_OK)
		goto cleanup;
	close(localfd);
	localfd = -1;

	if (repo->signature_type == SIG_FINGERPRINT && repo->trusted_fp == NULL) {
		if (pkg_repo_load_fingerprints(repo) != EPKG_OK) {
			rc = EPKG_FATAL;
			goto cleanup;
		}
	}

	/* Map meta file for extracting pubkeys from it */
	if ((localfd = openat(repo->dfd, "meta", O_RDONLY | O_CLOEXEC)) == -1) {
		pkg_emit_errno("pkg_repo_fetch_meta", "cannot open meta fetched");
		rc = EPKG_FATAL;
		goto cleanup;
	}

	if (fstat(localfd, &st) == -1) {
		pkg_emit_errno("pkg_repo_fetch_meta", "cannot stat meta fetched");
		rc = EPKG_FATAL;
		goto cleanup;
	}

	map = mmap(NULL, st.st_size, PROT_READ, MAP_SHARED, localfd, 0);
	if (map == MAP_FAILED) {
		map = NULL;
		pkg_emit_errno("pkg_repo_fetch_meta", "cannot mmap meta fetched");
		rc = EPKG_FATAL;
		goto cleanup;
	}

	if (repo->signature_type == SIG_FINGERPRINT) {
		const char *signer_name = NULL;

		cbdata.len = st.st_size;
		cbdata.map = map;
		hash_foreach(sc, it) {
			s = (struct sig_cert *) it.value;
			if (s->siglen != 0 && s->certlen == 0) {
				/*
				 * We need to load this pubkey from meta
				 */
				cbdata.name = s->name;
				if (pkg_emit_sandbox_get_string(pkg_repo_meta_extract_pubkey, &cbdata,
						(char **)&s->cert, &s->certlen) != EPKG_OK) {
					rc = EPKG_FATAL;
					goto cleanup;
				}
				s->cert_allocated = true;
			}
		}

		if (!pkg_repo_check_fingerprint(repo, sc, true)) {
			rc = EPKG_FATAL;
			goto cleanup;
		}

		ret = EPKG_FATAL;
		hash_foreach(sc, it) {
			s = (struct sig_cert *) it.value;

			/*
			 * Just as above, each one may have a different type associated with
			 * it, so grab a new one each time.
			 */
			if (sctx == NULL || !STREQ(s->type, signer_name)) {
				ret = pkgsign_new_verify(s->type, &sctx);
				if (ret != EPKG_OK) {
					pkg_emit_error("'%s' signer not found", s->type);
					rc = EPKG_FATAL;
					goto cleanup;
				}

				signer_name = pkgsign_impl_name(sctx);
			}

			ret = pkgsign_verify_cert(sctx, s->cert, s->certlen, s->sig, s->siglen,
				localfd);
			if (ret == EPKG_OK && s->trusted) {
				pkg_debug(1, "Signature verified with trusted fingerprint");
				break;
			}
			ret = EPKG_FATAL;
		}
		if (ret != EPKG_OK) {
			pkg_emit_error("No trusted certificate has been used "
				"to sign the repository");
			rc = EPKG_FATAL;
			goto cleanup;
		}
	}

load_meta:
	if ((rc = pkg_repo_meta_load(localfd, &nmeta)) != EPKG_OK)
		goto cleanup;

set_meta:
	if (repo->meta != NULL)
		pkg_repo_meta_free(repo->meta);

	repo->meta = nmeta;

cleanup:
	if (map != NULL)
		munmap(map, st.st_size);

	if (sc != NULL)
		pkg_repo_signatures_free(sc);

	if (remotefd != -1)
		close(remotefd);
	if (localfd != -1)
		close(localfd);

	/* never leave a meta file that failed verification or loading behind */
	if (rc != EPKG_OK && !keep_local)
		unlinkat(repo->dfd, "meta", 0);

	return (rc);
}

static struct fingerprint *
pkg_repo_parse_fingerprint(ucl_object_t *obj)
{
	const ucl_object_t *cur;
	ucl_object_iter_t it = NULL;
	const char *function = NULL, *fp = NULL;
	checksum_type_t fct = HASH_UNKNOWN;
	struct fingerprint *f = NULL;
	const char *key;

	while ((cur = ucl_iterate_object(obj, &it, true))) {
		key = ucl_object_key(cur);
		if (cur->type != UCL_STRING)
			continue;

		if (STRIEQ(key, "function")) {
			function = ucl_object_tostring(cur);
			continue;
		}

		if (STRIEQ(key, "fingerprint")) {
			fp = ucl_object_tostring(cur);
			continue;
		}
	}

	if (fp == NULL || function == NULL)
		return (NULL);

	if (STRIEQ(function, "sha256"))
		fct = HASH_SHA256;
	else if (STRIEQ(function, "sha512"))
		fct = HASH_SHA512;

	if (fct == HASH_UNKNOWN) {
		pkg_emit_error("Unsupported hashing function: %s", function);
		return (NULL);
	}

	f = xcalloc(1, sizeof(struct fingerprint));
	f->type = fct;
	strlcpy(f->hash, fp, sizeof(f->hash));

	return (f);
}

static struct fingerprint *
pkg_repo_load_fingerprint(const char *dir, const char *filename)
{
	ucl_object_t *obj = NULL;
	struct ucl_parser *p = NULL;
	char path[MAXPATHLEN];
	struct fingerprint *f = NULL;
	int fd;

	snprintf(path, sizeof(path), "%s/%s", dir, filename);
	fd = openat(ctx.rootfd, RELATIVE_PATH(path), O_RDONLY | O_CLOEXEC);
	if (fd == -1 && ctx.pkg_rootdir != NULL) {
		/* Fallback: try the path on the host when using -r */
		fd = open(path, O_RDONLY | O_CLOEXEC);
	}
	if (fd == -1) {
		pkg_emit_error("cannot load fingerprints from %s: %s",
				path, strerror(errno));
		return (NULL);
	}

	p = ucl_parser_new(UCL_PARSER_NO_FILEVARS);

	if (!ucl_parser_add_fd(p, fd)) {
		pkg_emit_error("cannot parse fingerprints: %s", ucl_parser_get_error(p));
		ucl_parser_free(p);
		close(fd);
		return (NULL);
	}

	obj = ucl_parser_get_object(p);
	close(fd);

	/* Silently return if obj is NULL */
	if (!obj)
		return(NULL);

	if (obj->type == UCL_OBJECT)
		f = pkg_repo_parse_fingerprint(obj);

	ucl_object_unref(obj);
	ucl_parser_free(p);

	return (f);
}

static int
pkg_repo_load_fingerprints_from_path(const char *path, hash_t **f)
{
	DIR *d;
	int fd;
	struct dirent *ent;
	struct fingerprint *finger = NULL;

	*f = NULL;

	fd = openat(ctx.rootfd, RELATIVE_PATH(path), O_DIRECTORY | O_CLOEXEC);
	if (fd == -1 && ctx.pkg_rootdir != NULL) {
		/* Fallback: try the path on the host when using -r */
		fd = open(path, O_DIRECTORY | O_CLOEXEC);
	}
	if (fd == -1) {
		pkg_emit_error("Error opening the trusted directory %s", path);
		return (EPKG_FATAL);
	}
	if ((d = fdopendir(fd)) == NULL) {
		pkg_emit_error("Error fdopening the trusted directory %s", path);
		return (EPKG_FATAL);
	}

	while ((ent = readdir(d))) {
		if (STREQ(ent->d_name, ".") ||
		    STREQ(ent->d_name, ".."))
			continue;
		finger = pkg_repo_load_fingerprint(path, ent->d_name);
		/* Two files with the same fingerprint: the table owns the first
		 * occurrence, free the dropped one. */
		if (finger != NULL &&
		    !hash_safe_add(*f, finger->hash, finger, NULL))
			free(finger);
	}

	closedir(d);

	return (EPKG_OK);
}

int
pkg_repo_load_fingerprints(struct pkg_repo *repo)
{
	char path[MAXPATHLEN];
	struct stat st;

	snprintf(path, sizeof(path), "%s/trusted", pkg_repo_fingerprints(repo));

	if ((pkg_repo_load_fingerprints_from_path(path, &repo->trusted_fp)) != EPKG_OK) {
		pkg_emit_error("Error loading trusted certificates");
		return (EPKG_FATAL);
	}

	if (hash_count(repo->trusted_fp) == 0) {
		pkg_emit_error("No trusted certificates");
		return (EPKG_FATAL);
	}

	snprintf(path, sizeof(path), "%s/revoked", pkg_repo_fingerprints(repo));
	/* Absence of revoked certificates is not a fatal error */
	if (fstatat(ctx.rootfd, RELATIVE_PATH(path), &st, 0) != -1 ||
	    (ctx.pkg_rootdir != NULL && stat(path, &st) != -1)) {
		if ((pkg_repo_load_fingerprints_from_path(path, &repo->revoked_fp)) != EPKG_OK) {
			pkg_emit_error("Error loading revoked certificates");
			return (EPKG_FATAL);
		}
	}

	return (EPKG_OK);
}


int
pkg_repo_fetch_package(struct pkg *pkg)
{
	struct pkg_repo *repo;

	if (pkg->repo == NULL) {
		pkg_emit_error("Trying to fetch package without repository");
		return (EPKG_FATAL);
	}

	repo = pkg->repo;
	if (repo->ops->fetch_pkg == NULL) {
		pkg_emit_error("Repository %s does not support fetching", repo->name);
		return (EPKG_FATAL);
	}

	return (repo->ops->fetch_pkg(repo, pkg));
}

int
pkg_repo_mirror_package(struct pkg *pkg, const char *destdir, bool symlink)
{
	struct pkg_repo *repo;

	if (pkg->repo == NULL) {
		pkg_emit_error("Trying to mirror package without repository");
		return (EPKG_FATAL);
	}

	repo = pkg->repo;
	if (repo->ops->mirror_pkg == NULL) {
		pkg_emit_error("Repository %s does not support mirroring", repo->name);
		return (EPKG_FATAL);
	}

	return (repo->ops->mirror_pkg(repo, pkg, destdir, symlink));
}

int
pkg_repo_cached_name(struct pkg *pkg, char *dest, size_t destlen)
{
	struct pkg_repo *repo;

	if (pkg->repo == NULL)
		return (EPKG_FATAL);

	repo = pkg->repo;
	if (repo->ops->get_cached_name == NULL)
		return (EPKG_FATAL);

	return (repo->ops->get_cached_name(repo, pkg, dest, destlen));
}
