/*-
 * Copyright (c) 2011-2025 Baptiste Daroussin <bapt@FreeBSD.org>
 * Copyright (c) 2011-2012 Julien Laffaye <jlaffaye@FreeBSD.org>
 * Copyright (c) 2011-2012 Marin Atanasov Nikolov <dnaeon@gmail.com>
 * Copyright (c) 2012-2013 Matthew Seaman <matthew@FreeBSD.org>
 * Copyright (c) 2014 Vsevolod Stakhov <vsevolod@FreeBSD.org>
 * Copyright (c) 2023-2024 Serenity Cyber Security, LLC
 *                         Author: Gleb Popov <arrowd@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "pkg_config.h"

#include <sys/types.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/file.h>
#include <sys/time.h>
#include <sys/wait.h>

#include <archive_entry.h>
#include <assert.h>
#include <fts.h>
#include <libgen.h>
#include <sqlite3.h>
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include <unistd.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <fcntl.h>
#include <dirent.h>

#include "pkg.h"
#include "private/event.h"
#include "private/utils.h"
#include "private/pkg.h"
#include "private/pkgdb.h"
#include "private/pkgsign.h"
#include "private/filesdb.h"

enum {
	MSG_PKG_DONE=0,
	MSG_PKG_READY,
};

static int pkg_repo_pack_db(const char *name, const char *archive, char *path,
    struct pkgsign_ctx *ctx, struct pkg_repo_create *prc);
static int pack_sign(struct packing *pack, struct pkgsign_ctx *sctx,
    const char *path, const char *name);
static int pack_command_sign(struct packing *pack, struct pkgsign_ctx *sctx,
    const char *path, const char *cmd, const char *name);

/* Strip the hash directories a package is already stored in, in place */
static char *
hash_strip_dir(char *dir)
{
	const char *base;

	for (;;) {
		base = strrchr(dir, '/');
		base = (base != NULL) ? base + 1 : dir;
		if (!STREQ(base, PKG_HASH_DIR))
			return (dir);
		dir = get_dirname(dir);
	}
}

static int
hash_file(struct pkg_repo_meta *meta, struct pkg *pkg, char *path)
{
	char tmp_repo[MAXPATHLEN] = { 0 };
	char tmp_name[MAXPATHLEN] = { 0 };
	char repo_name[MAXPATHLEN] = { 0 };
	char hash_name[MAXPATHLEN] = { 0 };
	char link_name[MAXPATHLEN] = { 0 };
	char *rel_repo = NULL;
	char *rel_dir = NULL;
	char *rel_link = NULL;
	char *ext = NULL;
	size_t rootlen;

	/* Don't rename symlinks */
	if (is_link(path))
		return (EPKG_OK);

	ext = strrchr(path, '.');

	rel_repo = path;
	if (strncmp(rel_repo, meta->repopath, strlen(meta->repopath)) == 0) {
		rel_repo += strlen(meta->repopath);
		while (rel_repo[0] == '/')
			rel_repo++;
	}
	/* The root of the repository, without the separators following it */
	rootlen = rel_repo - path;
	while (rootlen > 1 && path[rootlen - 1] == '/')
		rootlen--;

	/*
	 * Only strip the hash directories below the root, which may be named
	 * like one.
	 */
	strlcpy(tmp_repo, rel_repo, sizeof(tmp_repo));
	rel_repo = hash_strip_dir(get_dirname(tmp_repo));
	if (rootlen == 0)
		strlcpy(tmp_name, rel_repo, sizeof(tmp_name));
	else if (STREQ(rel_repo, "."))
		snprintf(tmp_name, sizeof(tmp_name), "%.*s", (int)rootlen, path);
	else
		snprintf(tmp_name, sizeof(tmp_name), "%.*s/%s", (int)rootlen,
		    path, rel_repo);
	rel_dir = tmp_name;

	pkg_snprintf(repo_name, sizeof(repo_name), "%S/%S/%n-%v%S%z%S",
	    rel_repo, PKG_HASH_DIR, pkg, pkg, PKG_HASH_SEPSTR, pkg, ext);
	pkg_snprintf(link_name, sizeof(repo_name), "%S/%n-%v%S",
	    rel_dir, pkg, pkg, ext);
	pkg_snprintf(hash_name, sizeof(hash_name), "%S/%S/%n-%v%S%z%S",
	    rel_dir, PKG_HASH_DIR, pkg, pkg, PKG_HASH_SEPSTR, pkg, ext);
	rel_link = (char *)&hash_name;
	rel_link += strlen(rel_dir);
	while (rel_link[0] == '/')
		rel_link++;

	strlcat(tmp_name, "/" PKG_HASH_DIR, sizeof(tmp_name));
	if (!is_dir(tmp_name)) {
		pkg_debug(1, "Making directory: %s", tmp_name);
		(void)pkg_mkdirs(tmp_name);
	}

	if (!STREQ(path, hash_name)) {
		pkg_debug(1, "Rename the pkg from: %s to: %s", path, hash_name);
		if (rename(path, hash_name) == -1) {
			pkg_emit_errno("rename", hash_name);
			return (EPKG_FATAL);
		}
	}
	if (meta->hash_symlink) {
		pkg_debug(1, "Symlinking pkg file from: %s to: %s", rel_link,
		    link_name);
		(void)unlink(link_name);
		if (symlink(rel_link, link_name) == -1) {
			pkg_emit_errno("symlink", link_name);
			return (EPKG_FATAL);
		}
	}
	free(pkg->repopath);
	pkg->repopath = xstrdup(repo_name);

	return (EPKG_OK);
}


struct pkg_fts_item {
	char *fts_accpath;
	char *pkg_path;
	char *fts_name;
	off_t fts_size;
	int fts_info;
};
typedef vec_t(struct pkg_fts_item *) fts_item_t;

static struct pkg_fts_item*
pkg_create_repo_fts_new(FTSENT *fts, const char *root_path)
{
	struct pkg_fts_item *item;
	char *pkg_path;

	item = xmalloc(sizeof(*item));
	item->fts_accpath = xstrdup(fts->fts_accpath);
	item->fts_name = xstrdup(fts->fts_name);
	item->fts_size = fts->fts_statp->st_size;
	item->fts_info = fts->fts_info;

	pkg_path = fts->fts_path;
	pkg_path += strlen(root_path);
	while (pkg_path[0] == '/')
		pkg_path++;

	item->pkg_path = xstrdup(pkg_path);

	return (item);
}

static void
pkg_create_repo_fts_free(struct pkg_fts_item *item)
{
	free(item->fts_accpath);
	free(item->pkg_path);
	free(item->fts_name);
	free(item);
}

static int
pkg_create_repo_read_fts(fts_item_t *items, FTS *fts,
	const char *repopath, size_t *plen, struct pkg_repo_meta *meta)
{
	FTSENT *fts_ent;
	struct pkg_fts_item *fts_cur;
	char *ext;
	int linklen = 0;
	char tmp_name[MAXPATHLEN] = { 0 };
	char repo_path[MAXPATHLEN];
	size_t repo_path_len;

	if (realpath(repopath, repo_path) == NULL) {
		pkg_emit_errno("invalid repo path", repopath);
		return (EPKG_FATAL);
	}
	repo_path_len = strlen(repo_path);
	errno = 0;

	while ((fts_ent = fts_read(fts)) != NULL) {
		/*
		 * Skip directories starting with '.' to avoid Poudriere
		 * symlinks.
		 */
		if ((fts_ent->fts_info == FTS_D ||
		    fts_ent->fts_info == FTS_DP) &&
		    fts_ent->fts_namelen > 2 &&
		    fts_ent->fts_name[0] == '.') {
			fts_set(fts, fts_ent, FTS_SKIP);
			continue;
		}
		/*
		 * Ignore 'Latest' directory as it is just symlinks back to
		 * already-processed packages.
		 */
		if ((fts_ent->fts_info == FTS_D ||
		    fts_ent->fts_info == FTS_DP ||
		    fts_ent->fts_info == FTS_SL) &&
		    STREQ(fts_ent->fts_name, "Latest")) {
			fts_set(fts, fts_ent, FTS_SKIP);
			continue;
		}
		/* Follow symlinks. */
		if (fts_ent->fts_info == FTS_SL) {
			/*
			 * Skip symlinks pointing inside the repo
			 * and dead symlinks
			 */
			if (realpath(fts_ent->fts_path, tmp_name) == NULL)
				continue;
			if (strncmp(repo_path, tmp_name, repo_path_len) == 0)
				continue;
			/* Skip symlinks to hashed packages */
			if (meta->hash) {
				linklen = readlink(fts_ent->fts_path,
				    (char *)&tmp_name, MAXPATHLEN);
				if (linklen < 0)
					continue;
				tmp_name[linklen] = '\0';
				if (strstr(tmp_name, PKG_HASH_DIR) != NULL)
					continue;
			}
			fts_set(fts, fts_ent, FTS_FOLLOW);
			/* Restart. Next entry will be the resolved file. */
			continue;
		}
		/* Skip everything that is not a file */
		if (fts_ent->fts_info != FTS_F)
			continue;

		ext = strrchr(fts_ent->fts_name, '.');

		if (ext == NULL)
			continue;

		if (!packing_is_valid_format(ext + 1))
			continue;

		/* skip all files which are not .pkg */
		if (!ctx.repo_accept_legacy_pkg && !STREQ(ext + 1, "pkg"))
			continue;


		*ext = '\0';

		if (pkg_repo_meta_is_old_file(fts_ent->fts_name, meta)) {
			unlink(fts_ent->fts_path);
			continue;
		}
		if (STREQ(fts_ent->fts_name, "meta") ||
				pkg_repo_meta_is_special_file(fts_ent->fts_name, meta)) {
			*ext = '.';
			continue;
		}

		*ext = '.';
		fts_cur = pkg_create_repo_fts_new(fts_ent, repopath);
		if (fts_cur == NULL)
			return (EPKG_FATAL);

		vec_push(items, fts_cur);
		(*plen) ++;
	}

	if (errno != 0) {
		pkg_emit_errno("fts_read", "pkg_create_repo_read_fts");
		return (EPKG_FATAL);
	}

	return (EPKG_OK);
}

struct thr_env {
	int ntask;
	bool failed;
	FILE *ffile;
	FILE *mfile;
	FILE *dfile;
	struct ucl_emitter_context *ctx;
	struct pkg_repo_meta *meta;
	fts_item_t fts_items;
	pthread_mutex_t nlock;
	pthread_mutex_t llock;
	pthread_mutex_t flock;
	pthread_cond_t cond;
	hash_t *file_dirs;
	int nfile_dirs;
};

static void *
pkg_create_repo_thread(void *arg)
{
	struct thr_env *te = (struct thr_env *)arg;
	int flags, ret = EPKG_OK;
	struct pkg *pkg = NULL;
	char *path;
	const char *repopath;
	struct pkg_fts_item *items = NULL;

	pkg_debug(1, "start worker to parse packages");

	if (te->ffile != NULL)
		flags = PKG_OPEN_MANIFEST_ONLY;
	else
		flags = PKG_OPEN_MANIFEST_ONLY | PKG_OPEN_MANIFEST_COMPACT;

	for (;;) {
		if (items != NULL)
			pkg_create_repo_fts_free(items);
		pthread_mutex_lock(&te->llock);
		if (te->fts_items.len == 0) {
			pthread_mutex_unlock(&te->llock);
			goto cleanup;
		}
		items = vec_pop(&te->fts_items);
		pthread_mutex_unlock(&te->llock);
		path = items->fts_accpath;
		repopath = items->pkg_path;
		if (pkg_open(&pkg, path, flags) == EPKG_OK) {
			struct stat st;

			pkg->sum = pkg_checksum_generate_package(path,
			    PKG_HASH_TYPE_BLAKE2_BASE32);
			if (pkg->sum == NULL || stat(path, &st) == -1) {
				/*
				 * The package could not be read, the catalogue
				 * would describe it with a bogus checksum: give
				 * up, and wake the main thread up before
				 * bailing out.
				 */
				pthread_mutex_lock(&te->nlock);
				te->failed = true;
				te->ntask++;
				pthread_cond_signal(&te->cond);
				pthread_mutex_unlock(&te->nlock);
				goto cleanup;
			}
			pkg->pkgsize = st.st_size;
			if (te->meta->hash) {
				ret = hash_file(te->meta, pkg, path);
				if (ret != EPKG_OK) {
					/*
					 * Wake the main thread up before
					 * bailing out: it waits for every
					 * item to be accounted for.
					 */
					pthread_mutex_lock(&te->nlock);
					te->failed = true;
					te->ntask++;
					pthread_cond_signal(&te->cond);
					pthread_mutex_unlock(&te->nlock);
					goto cleanup;
				}
			} else {
				pkg->repopath = xstrdup(repopath);
			}

			/*
			 * TODO: use pkg_checksum for new manifests
			 */
			pthread_mutex_lock(&te->flock);
			/*
			 * The data catalog and the per-package manifest must
			 * not contain file lists or directories: those belong
			 * only to the file database emitted via -l.  Always emit
			 * in compact form so that data.pkg is identical whether
			 * or not --list-files is used.
			 */
			ucl_object_t *o = pkg_emit_object(pkg,
			    PKG_MANIFEST_EMIT_COMPACT);
			ucl_object_emit_streamline_add_object(te->ctx, o);
			ucl_object_emit_file(o, UCL_EMIT_JSON_COMPACT, te->mfile);
			fprintf(te->mfile, "\n");
			ucl_object_unref(o);

			if (te->ffile != NULL) {
				pkg_emit_filelist(pkg, te->ffile,
				    &te->file_dirs, &te->nfile_dirs);
			}

			pthread_mutex_unlock(&te->flock);

			pkg_free(pkg);
		}
		pthread_mutex_lock(&te->nlock);
		te->ntask++;
		pthread_cond_signal(&te->cond);
		pthread_mutex_unlock(&te->nlock);
	}

cleanup:
	pkg_debug(1, "worker done");
	return (NULL);
}

#if defined (__linux__) || defined(_DARWIN_C_SOURCE) || defined (__APPLE__)
typedef const FTSENT *FTSENTP;
#else
typedef const FTSENT *const FTSENTP;
#endif

static int
fts_compare(FTSENTP *a, FTSENTP *b)
{
	/* Sort files before directories, then alpha order */
	if ((*a)->fts_info != FTS_D && (*b)->fts_info == FTS_D)
		return -1;
	if ((*a)->fts_info == FTS_D && (*b)->fts_info != FTS_D)
		return 1;
	return (strcmp((*a)->fts_name, (*b)->fts_name));
}

struct pkg_repo_create *
pkg_repo_create_new(void)
{
	struct pkg_repo_create *prc;

	prc = xcalloc(1, sizeof(*prc));
	prc->ofd = -1;

	return (prc);
}

void
pkg_repo_create_free(struct pkg_repo_create *prc)
{
	if (prc == NULL)
		return;
	pkg_repo_meta_free(prc->meta);
	if (prc->ofd != -1)
		close(prc->ofd);
	ucl_object_unref(prc->groups);
	free(prc);
}

static ucl_object_t*
ucl_load(int dfd, const char *name, ucl_object_t *schema)
{
	ucl_object_t *obj = NULL;
	int fd;
	struct ucl_schema_error err;

	fd = openat(dfd, name, O_RDONLY | O_CLOEXEC);
	if (fd == -1) {
		pkg_emit_error("Unable to open UCL file: %s", name);
		return (NULL);
	}

	obj = ucl_parse_fd(fd, name);
	close(fd);
	if (obj == NULL)
		return (NULL);

	if (!ucl_object_validate(schema, obj, &err)) {
		pkg_emit_error("UCL definition %s cannot be validated: %s",
		    name, err.msg);
		ucl_object_unref(obj);
		return (NULL);
	}

	return (obj);
}

static const char group_schema_str[] = ""
	"{"
	"  type = object;"
	"  properties: {"
	"    name: { type = string };"
	"    requires: { "
	"      type = array;"
	"      item = { type = string };"
	"    };"
	"    depends: { "
	"      type = array;"
	"      item = { type = string };"
	"    };"
	"    comment: { type = string };"
	"  };"
	"  required = [ name, comment ];"
	"};";

static const char expired_schema_str[] = ""
	"{"
	"  type = object;"
	"  properties: {"
	"    name: { type = string };"
	"    reason: { type = string };"
	"    replaced_by: { type = string };"
	"  };"
	"  required = [ name ];"
	"};";

static ucl_object_t *
open_schema(const char* schema_str, size_t schema_str_len)
{
	return (ucl_parse_buf(schema_str, schema_str_len - 1, "schema"));
}

static void
read_ucl_dir(struct pkg_repo_create *prc, const char *path, ucl_object_t *schema, void (*callback)(struct pkg_repo_create *prc, ucl_object_t* parsed_obj))
{
	int dfd = open(path, O_DIRECTORY | O_CLOEXEC);
	DIR *d;
	struct dirent *e;
	struct stat st;

	if (dfd == -1) {
		pkg_emit_error("Unable to open directory '%s'", path);
		return;
	}

	d = fdopendir(dfd);
	if (d == NULL) {
		pkg_emit_error("Unable to open directory '%s'", path);
		close(dfd);
		return;
	}

	while ((e = readdir(d)) != NULL) {
		const char *ext;
		ucl_object_t* parsed_obj;
		/* ignore all hidden files */
		if (e->d_name[0] == '.')
			continue;
		/* only consider files ending with .ucl */
		ext = strrchr(e->d_name, '.');
		if (ext == NULL)
			continue;
		if (!STREQ(ext, ".ucl"))
			continue;
		/* only regular files are considered */
		if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
			pkg_emit_errno("fstatat", e->d_name);
			goto cleanup;
		}
		if (!S_ISREG(st.st_mode))
			continue;
		parsed_obj = ucl_load(dirfd(d), e->d_name, schema);
		if (parsed_obj)
			callback (prc, parsed_obj);
	}
cleanup:
	closedir(d);
}

static void
append_groups(struct pkg_repo_create *prc, ucl_object_t* groups_obj)
{
	if (prc->groups == NULL)
		prc->groups = ucl_object_typed_new(UCL_ARRAY);
	ucl_array_append(prc->groups, groups_obj);
}

void
pkg_repo_create_set_groups(struct pkg_repo_create *prc, const char *path)
{
	ucl_object_t *schema;
	schema = open_schema(group_schema_str, sizeof(group_schema_str));

	read_ucl_dir(prc, path, schema, append_groups);

	ucl_object_unref(schema);
}

static void
append_expired_packages(struct pkg_repo_create *prc, ucl_object_t* expired_packages_obj)
{
	if (prc->expired_packages == NULL)
		prc->expired_packages = ucl_object_typed_new(UCL_ARRAY);
	ucl_array_append(prc->expired_packages, expired_packages_obj);
}

void
pkg_repo_create_set_expired_packages(struct pkg_repo_create *prc, const char *path)
{
	ucl_object_t *schema;
	schema = open_schema(expired_schema_str, sizeof(expired_schema_str));

	read_ucl_dir(prc, path, schema, append_expired_packages);

	ucl_object_unref(schema);
}

void
pkg_repo_create_set_create_filelist(struct pkg_repo_create *prc, bool val)
{
	prc->filelist = val;
}

void
pkg_repo_create_set_hash(struct pkg_repo_create *prc, bool val)
{
	prc->hash = val;
}

void
pkg_repo_create_set_hash_symlink(struct pkg_repo_create *prc, bool val)
{
	prc->hash_symlink = val;
}

void
pkg_repo_create_set_output_dir(struct pkg_repo_create *prc, const char *out)
{
	prc->outdir = out;
}

void
pkg_repo_create_set_metafile(struct pkg_repo_create *prc, const char *metafile)
{
	prc->metafile = metafile;
}

void
pkg_repo_create_set_sign(struct pkg_repo_create *prc, char **argv, int argc, pkg_password_cb *cb)
{
	int	 i;
	char	*cpos;
	sb_t	 cmd = sb_init();

	pkg_debug(1, "Got call to legacy signing option");

	pkg_repo_create_set_password_cb(prc, cb);

	/* Legacy calling convention for signing. Convert to new style. */
	if (argc == 1) {
		/* Should be rsa:path/to/key.pem */
		if ((cpos = strchr(argv[0], ':')) == NULL) {
			/* No type detected, assume "rsa" */
			pkg_repo_create_set_signtype(prc, "rsa");
			pkg_repo_create_set_signkey(prc, argv[0]);
		} else {
			cpos[0] = '\0';
			pkg_repo_create_set_signtype(prc, argv[0]);
			pkg_repo_create_set_signkey(prc, cpos + 1);
		}
	} else if (argc > 2) {
		/* Should be "signing_command: sign.sh arg arg" */
		if (STREQ(argv[0], "signing_command:")) {
			for (i = 1; i < argc; i++) {
				if (strspn(argv[i], " \t\n") > 0)
					sb_printf(&cmd, " \"%s\" ", argv[i]);
				else
					sb_printf(&cmd, " %s ", argv[i]);
			}
			/* This leaks the string. Not interested in taking over mem mgmt. */
			pkg_repo_create_set_signcmd(prc, sb_get(&cmd));
		}
	}
}

void
pkg_repo_create_set_password_cb(struct pkg_repo_create *prc, pkg_password_cb *cb)
{
	prc->sign.cb = cb;
}

void
pkg_repo_create_set_signtype(struct pkg_repo_create *prc, const char *signtype)
{
	prc->sign.type = signtype;
}

void
pkg_repo_create_set_signcmd(struct pkg_repo_create *prc, const char *signcmd)
{
	prc->sign.cmd = signcmd;
}

void
pkg_repo_create_set_signkey(struct pkg_repo_create *prc, const char *signkey)
{
	prc->sign.key = signkey;
}

static int
pkg_repo_pack_filelist(struct pkg_repo_create *prc, struct pkgsign_ctx *sctx)
{
	char list[MAXPATHLEN];
	char db[MAXPATHLEN];
	char archive[MAXPATHLEN];
	char member[MAXPATHLEN];
	struct stat st;
	struct packing *pack;
	int ffd, dfd;
	int ret = EPKG_OK;

	/* Nothing to ship when the creation did not produce a listing */
	if (prc->meta->filesdb == NULL || prc->meta->filesdb_archive == NULL)
		return (EPKG_OK);

	snprintf(list, sizeof(list), "%s/%s", prc->outdir, prc->meta->filesite);
	snprintf(db, sizeof(db), "%s/%s", prc->outdir, prc->meta->filesdb);
	snprintf(archive, sizeof(archive), "%s/%s", prc->outdir,
	    prc->meta->filesdb_archive);
	snprintf(member, sizeof(member), "%s", prc->meta->filesdb);

	/*
	 * The listing is not written at all when no package installs any
	 * file: there is nothing to ship in that case.
	 */
	if (stat(list, &st) == -1) {
		if (errno == ENOENT)
			return (EPKG_OK);
		pkg_emit_errno("stat", list);
		return (EPKG_FATAL);
	}

	/*
	 * Ship the listing packed and indexed: the clients look a path up
	 * without having to unpack the whole listing.
	 */
	ffd = open(list, O_RDONLY | O_CLOEXEC);
	if (ffd == -1)
		return (EPKG_FATAL);
	dfd = open(db, O_CREAT|O_TRUNC|O_WRONLY|O_CLOEXEC, 0644);
	if (dfd == -1) {
		close(ffd);
		return (EPKG_FATAL);
	}
	ret = pkg_filesdb_pack(ffd, dfd);
	close(ffd);
	close(dfd);
	if (ret != EPKG_OK) {
		unlink(db);
		return (EPKG_FATAL);
	}

	if (packing_init(&pack, archive, prc->meta->packing_format, -1,
	    ctx.compression_threads, (time_t)-1, true) != EPKG_OK) {
		unlink(db);
		return (EPKG_FATAL);
	}

	if (prc->sign.key != NULL)
		ret = pack_sign(pack, sctx, db, "signature.db");
	else if (prc->sign.cmd != NULL)
		ret = pack_command_sign(pack, sctx, db, prc->sign.cmd, member);
	if (packing_append_file_attr(pack, db, member, "root", "wheel", 0644,
	    0) != EPKG_OK)
		ret = EPKG_FATAL;

	if (packing_finish(pack) != EPKG_OK) {
		pkg_emit_error("cannot write %s.pkg", archive);
		ret = EPKG_FATAL;
	}
	unlink(list);
	unlink(db);

	return (ret);

}

static int
pkg_repo_create_pack_and_sign(struct pkg_repo_create *prc)
{
	char repo_path[MAXPATHLEN];
	char repo_archive[MAXPATHLEN];
	struct pkgsign_ctx *sctx = NULL;
	struct stat st;
	int ret = EPKG_OK, nfile = 0;
	const int files_to_pack = 4;

	if (prc->sign.type == NULL)
		prc->sign.type = "rsa";

	ret = pkgsign_new_sign(prc->sign.type, &sctx);
	if (ret != EPKG_OK) {
		pkg_emit_error("unknown sign type '%s'", prc->sign.type);
		return (EPKG_FATAL);
	}

	if (prc->sign.key != NULL) {

		pkg_debug(1, "Loading %s key from '%s' for signing", prc->sign.type, prc->sign.key);
		pkgsign_set(sctx, prc->sign.cb, prc->sign.key);
		ret = EPKG_OK;
	}

	pkg_emit_progress_start("Packing files for repository");
	pkg_emit_progress_tick(nfile++, files_to_pack);

	snprintf(repo_path, sizeof(repo_path), "%s/%s", prc->outdir,
	    prc->meta->manifests);
	snprintf(repo_archive, sizeof(repo_archive), "%s/%s", prc->outdir,
		prc->meta->manifests_archive);
	if (pkg_repo_pack_db(prc->meta->manifests, repo_archive, repo_path, sctx, prc) != EPKG_OK) {
		ret = EPKG_FATAL;
		goto cleanup;
	}

	pkg_emit_progress_tick(nfile++, files_to_pack);

	if (prc->filelist) {
		if (pkg_repo_pack_filelist(prc, sctx) != EPKG_OK) {
			ret = EPKG_FATAL;
			goto cleanup;
		}
	}

	pkg_emit_progress_tick(nfile++, files_to_pack);
	snprintf(repo_path, sizeof(repo_path), "%s/%s", prc->outdir, prc->meta->data);
	snprintf(repo_archive, sizeof(repo_archive), "%s/%s", prc->outdir,
	    prc->meta->data_archive);
	if (pkg_repo_pack_db(prc->meta->data, repo_archive, repo_path, sctx, prc) != EPKG_OK) {
		ret = EPKG_FATAL;
		goto cleanup;
	}

	pkg_emit_progress_tick(nfile++, files_to_pack);

	if (fstatat(prc->ofd, "meta.conf", &st, 0) == 0) {
		struct timespec ts[2] = {
			{
				.tv_sec = st.st_mtime,
				.tv_nsec = 0,
			},
			{
				.tv_sec = st.st_mtime,
				.tv_nsec = 0,
			},
		};
		snprintf(repo_archive, sizeof(repo_archive), "%s.pkg",
		    prc->meta->manifests_archive);
		utimensat(prc->ofd, repo_archive, ts, 0);
		if (prc->filelist) {
			snprintf(repo_archive, sizeof(repo_archive),
			    "%s.pkg", prc->meta->filesdb_archive);
			utimensat(prc->ofd, repo_archive, ts, 0);
		}
		snprintf(repo_archive, sizeof(repo_archive), "%s.pkg",
		    prc->meta->data_archive);
		utimensat(prc->ofd, repo_archive, ts, 0);
	}

cleanup:
	pkg_emit_progress_tick(files_to_pack, files_to_pack);

	pkgsign_free(sctx);

	return (ret);
}

struct dir_entry {
	char *path;
	int old_idx;
};

static int
dir_entry_cmp(const void *a, const void *b)
{
	const struct dir_entry *da = a;
	const struct dir_entry *db = b;
	return (strcmp(da->path, db->path));
}

int
pkg_repo_create(struct pkg_repo_create *prc, char *path)
{
	FTS *fts = NULL;
	int num_workers;
	pthread_t *threads;
	struct thr_env te = { 0 };
	size_t len;
	int fd;
	int dfd, ffd, mfd;
	int retcode = EPKG_FATAL;
	bool ships_filelist;
	ucl_object_t *meta_dump;
	char *repopath[2];

	if (prc->outdir == NULL)
		prc->outdir = path;

	te.dfile = te.mfile = NULL;

	if (!is_dir(path)) {
		pkg_emit_error("%s is not a directory", path);
		return (EPKG_FATAL);
	}

	errno = 0;
	if (!is_dir(prc->outdir)) {
		/* Try to create dir */
		if (errno == ENOENT) {
			if (mkdir(prc->outdir, 00755) == -1) {
				pkg_fatal_errno("cannot create output directory %s",
					prc->outdir);
			}
		}
		else {
			pkg_emit_error("%s is not a directory", prc->outdir);
			return (EPKG_FATAL);
		}
	}
	if ((prc->ofd = open(prc->outdir, O_DIRECTORY | O_CLOEXEC)) == -1) {
		pkg_emit_error("Cannot open %s", prc->outdir);
		return (EPKG_FATAL);
	}

	if (prc->metafile != NULL) {
		fd = open(prc->metafile, O_RDONLY | O_CLOEXEC);
		if (fd == -1) {
			pkg_emit_error("meta loading error while trying %s", prc->metafile);
			return (EPKG_FATAL);
		}
		if (pkg_repo_meta_load(fd, &prc->meta) != EPKG_OK) {
			pkg_emit_error("meta loading error while trying %s", prc->metafile);
			close(fd);
			return (EPKG_FATAL);
		}
		close(fd);
	} else {
		prc->meta = pkg_repo_meta_default();
	}
	prc->meta->repopath = path;
	prc->meta->hash = prc->hash;
	prc->meta->hash_symlink = prc->hash_symlink;

	te.meta = prc->meta;

	/* initialize mutexes & conditions */
	pthread_mutex_init(&te.nlock, 0);
	pthread_mutex_init(&te.llock, 0);
	pthread_mutex_init(&te.flock, 0);
	pthread_cond_init(&te.cond, 0);

	repopath[0] = path;
	repopath[1] = NULL;

	num_workers = pkg_object_int(pkg_config_get("WORKERS_COUNT"));
	if (num_workers <= 0) {
		num_workers = (int)sysconf(_SC_NPROCESSORS_ONLN);
		if (num_workers == -1)
			num_workers = 6;
	}

	if ((fts = fts_open(repopath, FTS_PHYSICAL|FTS_NOCHDIR, fts_compare)) == NULL) {
		pkg_emit_errno("fts_open", path);
		goto cleanup;
	}

	if ((mfd = openat(prc->ofd, prc->meta->manifests,
	     O_CREAT|O_TRUNC|O_WRONLY|O_CLOEXEC, 00644)) == -1) {
		goto cleanup;
	}
	if ((te.mfile = fdopen(mfd,"we")) == NULL) {
		goto cleanup;
	}

	if ((dfd = openat(prc->ofd, prc->meta->data,
	    O_CREAT|O_TRUNC|O_WRONLY|O_CLOEXEC, 00644)) == -1) {
		goto cleanup;
	}
	if ((te.dfile = fdopen(dfd,"we")) == NULL) {
		goto cleanup;
	}

	if (prc->filelist) {
		te.ffile = tmpfile();
		if (te.ffile == NULL)
			goto cleanup;
		te.file_dirs = NULL;
		te.nfile_dirs = 0;
	}

	len = 0;

	pkg_create_repo_read_fts(&te.fts_items, fts, path, &len, prc->meta);

	if (len == 0) {
		/* Nothing to do */
		pkg_emit_error("No package files have been found");
		goto cleanup;
	}

	/* Split items over all workers */
	num_workers = MIN(num_workers, len);

	/* Launch workers */
	pkg_emit_progress_start("Creating repository in %s", prc->outdir);

	threads = xcalloc(num_workers, sizeof(pthread_t));

	struct ucl_emitter_functions *f;
	ucl_object_t *obj = ucl_object_typed_new(UCL_OBJECT);
	/*
	 * Work around a bug in the streamline exporter which creates an invalid
	 * json if there is nothing in the object, prior to the streamline to
	 * start. So always add at least an empty groups array
	 */
	ucl_object_insert_key(obj,
	    prc->groups == NULL ? ucl_object_typed_new(UCL_ARRAY) : prc->groups,
	    "groups", 0, false);
	ucl_object_insert_key(obj,
	    prc->expired_packages == NULL ? ucl_object_typed_new(UCL_ARRAY) : prc->expired_packages,
	    "expired_packages", 0, false);
	f = ucl_object_emit_file_funcs(te.dfile);
	te.ctx = ucl_object_emit_streamline_new(obj, UCL_EMIT_JSON_COMPACT, f);
	ucl_object_t *ar = ucl_object_typed_new(UCL_ARRAY);
	ar->key = "packages";
	ar->keylen = sizeof("packages") -1;

	ucl_object_emit_streamline_start_container(te.ctx, ar);

	for (int i = 0; i < num_workers; i++) {
		pthread_create(&threads[i], NULL,
		    &pkg_create_repo_thread, &te);
	}

	pthread_mutex_lock(&te.nlock);
	while (te.ntask < len && !te.failed) {
		pthread_cond_wait(&te.cond, &te.nlock);
		pkg_emit_progress_tick(te.ntask, len);
	}
	pthread_mutex_unlock(&te.nlock);

	for (int i = 0; i < num_workers; i++)
		pthread_join(threads[i], NULL);
	free(threads);

	if (te.failed)
		goto cleanup;

	/*
	 * Nothing is shipped when no package installs any file: do not
	 * announce a file database the clients would fail to fetch.
	 */
	ships_filelist = prc->filelist && te.file_dirs != NULL;
	if (prc->filelist && !ships_filelist) {
		free(prc->meta->filesdb);
		prc->meta->filesdb = NULL;
		free(prc->meta->filesdb_archive);
		prc->meta->filesdb_archive = NULL;
	}

	/* Assemble filelist: write dictionary header + package data */
	if (ships_filelist) {
		FILE *final;
		char *line = NULL;
		size_t linecap = 0;
		ssize_t linelen;

		ffd = openat(prc->ofd, prc->meta->filesite,
		    O_CREAT|O_TRUNC|O_WRONLY|O_CLOEXEC, 00644);
		if (ffd != -1 && (final = fdopen(ffd, "we")) != NULL) {
			/*
			 * Sort directories and write a front-compressed
			 * dictionary.  Each line is "N suffix" where N
			 * is the number of bytes to keep from the
			 * previous path.  This is the same technique
			 * used by locate(1).
			 */
			struct dir_entry *dirs = xcalloc(te.nfile_dirs,
			    sizeof(struct dir_entry));
			hash_foreach(te.file_dirs, hit) {
				int idx = (int)(intptr_t)hit.value;
				dirs[idx].path = hit.key;
				dirs[idx].old_idx = idx;
			}
			qsort(dirs, te.nfile_dirs,
			    sizeof(struct dir_entry), dir_entry_cmp);

			int *old_to_new = xcalloc(te.nfile_dirs,
			    sizeof(int));
			for (int i = 0; i < te.nfile_dirs; i++)
				old_to_new[dirs[i].old_idx] = i;

			const char *prev = "";
			for (int i = 0; i < te.nfile_dirs; i++) {
				const char *cur = dirs[i].path;
				int common = 0;
				while (prev[common] != '\0' &&
				    cur[common] != '\0' &&
				    prev[common] == cur[common])
					common++;
				fprintf(final, "%d %s\n", common,
				    cur + common);
				prev = cur;
			}

			fprintf(final, "\n");

			/* Append package data, remapping directory indices */
			fflush(te.ffile);
			rewind(te.ffile);
			while ((linelen = getline(&line, &linecap,
			    te.ffile)) > 0) {
				if (linelen > 0 &&
				    line[linelen - 1] == '\n')
					line[--linelen] = '\0';
				if (linelen == 0) {
					fprintf(final, "\n");
					continue;
				}
				if (line[0] == '>') {
					long idx = strtol(line + 1,
					    NULL, 10);
					if (idx >= 0 &&
					    idx < te.nfile_dirs)
						fprintf(final, ">%d\n",
						    old_to_new[idx]);
					else
						fprintf(final, "%s\n",
						    line);
				} else {
					fprintf(final, "%s\n", line);
				}
			}

			free(old_to_new);
			free(dirs);
			free(line);

			if (fclose(final) != 0) {
				pkg_emit_errno("fclose", prc->meta->filesite);
				hash_destroy(te.file_dirs);
				te.file_dirs = NULL;
				goto cleanup;
			}
		} else {
			pkg_emit_errno("cannot create", prc->meta->filesite);
			if (ffd != -1)
				close(ffd);
			hash_destroy(te.file_dirs);
			te.file_dirs = NULL;
			goto cleanup;
		}
		hash_destroy(te.file_dirs);
		te.file_dirs = NULL;
	}

	ucl_object_emit_streamline_end_container(te.ctx);
	pkg_emit_progress_tick(len, len);
	ucl_object_emit_streamline_finish(te.ctx);
	ucl_object_emit_funcs_free(f);
	ucl_object_unref(obj);
	ucl_object_unref(ar);

	/* Write metafile */

	fd = openat(prc->ofd, "meta", O_CREAT|O_TRUNC|O_CLOEXEC|O_WRONLY,
	    0644);
	if (fd != -1) {
		meta_dump = pkg_repo_meta_to_ucl(prc->meta);
		ucl_object_emit_fd(meta_dump, UCL_EMIT_CONFIG, fd);
		close(fd);
		fd = openat(prc->ofd, "meta.conf",
		    O_CREAT|O_TRUNC|O_CLOEXEC|O_WRONLY, 0644);
		if (fd != -1) {
			ucl_object_emit_fd(meta_dump, UCL_EMIT_CONFIG, fd);
			close(fd);;
		} else {
			pkg_emit_notice("cannot create metafile at 'meta.conf'");
		}
		ucl_object_unref(meta_dump);
	}
	else {
		pkg_emit_notice("cannot create metafile at 'meta'");
	}
	retcode = EPKG_OK;
cleanup:
	if (te.mfile != NULL && fclose(te.mfile) != 0) {
		pkg_emit_errno("fclose", prc->meta->manifests);
		retcode = EPKG_FATAL;
	}
	if (te.ffile != NULL && fclose(te.ffile) != 0) {
		pkg_emit_errno("fclose", "filelist");
		retcode = EPKG_FATAL;
	}
	if (te.dfile != NULL && fclose(te.dfile) != 0) {
		pkg_emit_errno("fclose", prc->meta->data);
		retcode = EPKG_FATAL;
	}
	if (fts != NULL)
		fts_close(fts);

	vec_free_and_free(&te.fts_items, pkg_create_repo_fts_free);

	if (retcode != EPKG_OK)
		return (retcode);

	return (pkg_repo_create_pack_and_sign(prc));
}

static int
pkg_repo_sign(const char *path, struct pkgsign_ctx *sctx, const char *cmd, char **sig,
    size_t *siglen, char **sigtype, char **cert, size_t *certlen)
{
	FILE *fps[2];
	char *digest;
	sb_t sigstr = sb_init();
	sb_t certstr = sb_init();
	sb_t typestr = sb_init();
	char *line = NULL;
	sb_t *buf = NULL;
	size_t linecap = 0;
	ssize_t linelen;
	pid_t spid;
	int pstatus, ret = EPKG_OK;
	bool end_seen = false;

	assert(sctx);

	digest = pkg_checksum_file(path, pkgsign_get_digest(sctx));
	if (!digest)
		return (EPKG_FATAL);

	pkg_debug(1, "running signing command: '%s' on input %s", cmd, digest);
	if ((spid = process_spawn_pipe(fps, cmd)) < 0) {
		ret = EPKG_FATAL;
		goto done;
	}

	fprintf(fps[1], "%s\n", digest);
	fflush(fps[1]);

	while ((linelen = getline(&line, &linecap, fps[0])) > 0 ) {
		if (STREQ(line, "SIGNATURE\n")) {
			buf = &sigstr;
			continue;
		} else if (STREQ(line, "CERT\n")) {
			buf = &certstr;
			continue;
		} else if (STREQ(line, "TYPE\n")) {
			buf = &typestr;
			continue;
		} else if (STREQ(line, "END\n")) {
			end_seen = true;
			break;
		}
		if (buf != NULL)
			sb_cat_n(buf, line, linelen * 1);
	}
	free(line);

	*sigtype = sb_get(&typestr);
	*certlen = certstr.len;
	*cert = sb_get(&certstr);
	*siglen = sigstr.len;
	*sig = sb_get(&sigstr);

	/*
	 * cert could be DER-encoded rather than PEM, so strip off any trailing
	 * END marker if we ran over it.
	 */
	if (!end_seen && *certlen >= 4 &&
	    STREQ(&(*cert)[*certlen - 4], "END\n"))
		*certlen -= 4;

	/* remove the latest \n */
	if (*siglen > 0 && (*sig)[*siglen - 1] == '\n')
		(*siglen)--;

	fclose(fps[0]);
	fclose(fps[1]);

	pid_t wpid;
	if (end_seen) {
		/* do not block if the signer keeps running after END */
		do {
			wpid = waitpid(spid, &pstatus, WNOHANG);
		} while (wpid == -1 && errno == EINTR);
	} else {
		do {
			wpid = waitpid(spid, &pstatus, 0);
		} while (wpid == -1 && errno == EINTR);
	}
	if (wpid == spid) {
		if (WIFEXITED(pstatus) && WEXITSTATUS(pstatus) != 0) {
			pkg_emit_error("signing command '%s' exited with status %d",
			    cmd, WEXITSTATUS(pstatus));
			ret = EPKG_FATAL;
		} else if (WIFSIGNALED(pstatus)) {
			/* signer may hit SIGPIPE if it writes after END */
			if (!(end_seen && WTERMSIG(pstatus) == SIGPIPE)) {
				pkg_emit_error("signing command '%s' was killed by signal %d",
				    cmd, WTERMSIG(pstatus));
				ret = EPKG_FATAL;
			}
		}
	}
	if (ret == EPKG_OK && (*siglen == 0 || *certlen == 0)) {
		pkg_emit_error("signing command '%s' produced no usable signature",
		    cmd);
		ret = EPKG_FATAL;
	}

done:
	free(digest);

	return (ret);
}

static int
pack_sign(struct packing *pack, struct pkgsign_ctx *sctx, const char *path,
    const char *name)
{
	unsigned char *sigret = NULL;
	const char *sigtype;
	size_t siglen = 0;
	struct iovec iov[2];
	char buf[32];
	int offset, size;

	if (sctx == NULL)
		return (EPKG_FATAL);

	if (pkgsign_sign(sctx, path, &sigret, &siglen) != EPKG_OK) {
		free(sigret);
		return (EPKG_FATAL);
	}

	offset = 0;
	sigtype = pkgsign_impl_name(sctx);
	if (!STREQ(sigtype, "rsa")) {
		size = snprintf(buf, sizeof(buf), "%s%s$", PKGSIGN_HEAD, sigtype);
		if (size >= (int)sizeof(buf)) {
			free(sigret);
			return (EPKG_FATAL);
		}

		iov[offset].iov_base = buf;
		iov[offset++].iov_len = size;
	}

	iov[offset].iov_base = sigret;
	iov[offset++].iov_len = siglen;

	if (packing_append_iovec(pack, name, iov, offset) != EPKG_OK) {
		free(sigret);
		return (EPKG_FATAL);
	}
	free(sigret);

	return (EPKG_OK);
}

static int
pack_command_sign(struct packing *pack, struct pkgsign_ctx *sctx, const char *path,
    const char *cmd, const char *name)
{
	size_t pub_len = 0, signature_len = 0;
	char fname[MAXPATHLEN];
	char *sig, *sigtype, *pub;
	char buf[32];
	struct iovec iov[2];
	int offset, size;

	assert(sctx);

	sig = NULL;
	pub = NULL;
	sigtype = NULL;

	if (pkg_repo_sign(path, sctx, cmd, &sig, &signature_len, &sigtype, &pub,
	    &pub_len) != EPKG_OK) {
		free(sig);
		free(pub);
		free(sigtype);
		return (EPKG_FATAL);
	}

	offset = 0;
	snprintf(fname, sizeof(fname), "%s.sig", name);
	if (*sigtype != '\0' && !STREQ(sigtype, "rsa")) {
		int typelen;

		typelen = strlen(sigtype);
		if (sigtype[typelen - 1] == '\n')
			sigtype[--typelen] = '\0';
		size = snprintf(buf, sizeof(buf), "%s%s$", PKGSIGN_HEAD, sigtype);
		free(sigtype);
		if (size >= (int)sizeof(buf)) {
			free(sig);
			free(pub);
			return (EPKG_FATAL);
		}

		iov[offset].iov_base = buf;
		iov[offset++].iov_len = size;
	} else {
		free(sigtype);
	}

	iov[offset].iov_base = sig;
	iov[offset].iov_len = signature_len;

	if (packing_append_iovec(pack, fname, iov, offset + 1) != EPKG_OK) {
		free(sig);
		free(pub);
		return (EPKG_FATAL);
	}
	free(sig);

	snprintf(fname, sizeof(fname), "%s.pub", name);
	iov[offset].iov_base = pub;
	iov[offset].iov_len = pub_len;
	if (packing_append_iovec(pack, fname, iov, offset + 1) != EPKG_OK) {
		free(pub);
		return (EPKG_FATAL);
	}
	free(pub);

	return (EPKG_OK);
}

static int
pkg_repo_pack_db(const char *name, const char *archive, char *path,
    struct pkgsign_ctx *sctx, struct pkg_repo_create *prc)
{
	struct packing *pack;
	int ret = EPKG_OK;

	assert(sctx);

	if (packing_init(&pack, archive, prc->meta->packing_format, -1,
	    ctx.compression_threads, (time_t)-1, true) != EPKG_OK)
		return (EPKG_FATAL);

	if (prc->sign.key != NULL) {
		ret = pack_sign(pack, sctx, path, "signature");
	} else if (prc->sign.cmd != NULL) {
		ret = pack_command_sign(pack, sctx, path, prc->sign.cmd, name);
	}
	if (packing_append_file_attr(pack, path, name, "root", "wheel", 0644,
	    0) != EPKG_OK)
		ret = EPKG_FATAL;

	if (packing_finish(pack) != EPKG_OK) {
		pkg_emit_error("cannot write %s.pkg", archive);
		ret = EPKG_FATAL;
	}
	unlink(path);

	return (ret);
}
