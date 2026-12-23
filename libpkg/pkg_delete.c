/*-
 * SPDX-License-Identifier: LicenseRef-scancode-bsd-unchanged
 *
 * Copyright (c) 2011-2026 Baptiste Daroussin <bapt@FreeBSD.org>
 * Copyright (c) 2011-2012 Julien Laffaye <jlaffaye@FreeBSD.org>
 * Copyright (c) 2011 Will Andrews <will@FreeBSD.org>
 * Copyright (c) 2011 Philippe Pepiot <phil@philpep.org>
 * Copyright (c) 2014 Vsevolod Stakhov <vsevolod@FreeBSD.org>
 * Copyright (c) 2023 Serenity Cyber Security, LLC
 *                    Author: Gleb Popov <arrowd@FreeBSD.org>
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

#ifdef HAVE_CONFIG_H
#include "pkg_config.h"
#endif

#include <assert.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>

#include <bsd_compat.h>

#include "pkg.h"
#include "private/event.h"
#include "private/pkg.h"
#include "private/pkgdb.h"
#include "private/utils.h"

#if defined(UF_NOUNLINK)
#define NOCHANGESFLAGS	(UF_IMMUTABLE | UF_APPEND | UF_NOUNLINK | SF_IMMUTABLE | SF_APPEND | SF_NOUNLINK)
#else
#define NOCHANGESFLAGS	(UF_IMMUTABLE | UF_APPEND | SF_IMMUTABLE | SF_APPEND)
#endif

/*
 * Run the pre or post deinstall scripts and the per-package triggers of the
 * matching phase.  A failure is only fatal when the caller asked for it
 * (developer mode or noexec) as the removal itself can still go on.
 */
static int
pkg_delete_scripts(struct pkg *pkg, pkg_lua_script lua, pkg_script shell,
    trigger_phase_t phase, int flags)
{
	bool	 noexec;
	int	 ret;

	noexec = ((flags & PKG_DELETE_NOEXEC) == PKG_DELETE_NOEXEC);

	if (pkg_open_root_fd(pkg) != EPKG_OK)
		return (EPKG_FATAL);

	ret = pkg_lua_script_run(pkg, lua, false);
	if (ret != EPKG_OK && ctx.developer_mode)
		return (ret);

	ret = pkg_script_run(pkg, shell, false, noexec);
	if (ret != EPKG_OK && (ctx.developer_mode || noexec))
		return (ret);

	triggers_execute_perpackage(pkg, phase,
	    (flags & PKG_DELETE_UPGRADE) != 0);

	return (EPKG_OK);
}

int
pkg_delete(struct pkg *pkg, struct pkg *rpkg, struct pkgdb *db, int flags,
    struct triggers *t, struct deferred_rc *rc)
{
	sb_t message = sb_init();
	int		 ret, cancel = 0;
	bool		 handle_rc = false;
	const unsigned load_flags = PKG_LOAD_RDEPS|PKG_LOAD_FILES|PKG_LOAD_DIRS|
					PKG_LOAD_SCRIPTS|PKG_LOAD_ANNOTATIONS|PKG_LOAD_LUA_SCRIPTS;

	assert(pkg != NULL);
	assert(db != NULL);

	if (pkgdb_ensure_loaded(db, pkg, load_flags) != EPKG_OK)
		return (EPKG_FATAL);
	if (rpkg != NULL && pkgdb_ensure_loaded(db, rpkg, load_flags) != EPKG_OK)
		return (EPKG_FATAL);

	pkg_emit_deinstall_begin(pkg);

	/* If the package is locked */
	if (pkg->locked) {
		pkg_emit_locked(pkg, NULL);
		return (EPKG_LOCKED);
	}

	/*
	 * Record rc scripts for deferred stop at the end of the transaction,
	 * or stop them immediately if running outside a transaction.
	 */
	handle_rc = pkg_object_bool(pkg_config_get("HANDLE_RC_SCRIPTS"));
	if (handle_rc) {
		if (rc != NULL)
			pkg_deferred_rc_add(rc, pkg, PKG_RC_ATTR_STOP);
		else
			pkg_start_stop_rc_scripts(pkg, PKG_RC_ATTR_STOP);
	}

	if ((flags & PKG_DELETE_NOSCRIPT) == 0 &&
	    pkg_delete_scripts(pkg, PKG_LUA_PRE_DEINSTALL,
	    PKG_SCRIPT_PRE_DEINSTALL, TRIGGER_PHASE_PRE_DEINSTALL,
	    flags) != EPKG_OK)
		return (EPKG_FATAL);

	if ((flags & PKG_DELETE_KEEPFILES) == 0) {
		ret = pkg_delete_files(db, pkg, rpkg, flags, t);
		if (ret == EPKG_CANCEL)
			cancel = 1;
		else if (ret != EPKG_OK)
			return (ret);
	}

	if ((flags & PKG_DELETE_NOSCRIPT) == 0 &&
	    pkg_delete_scripts(pkg, PKG_LUA_POST_DEINSTALL,
	    PKG_SCRIPT_POST_DEINSTALL, TRIGGER_PHASE_POST_DEINSTALL,
	    flags) != EPKG_OK)
		return (EPKG_FATAL);

	if ((flags & PKG_DELETE_KEEPFILES) == 0) {
		ret = pkg_delete_dirs(db, pkg, NULL);
		if (ret != EPKG_OK)
			return (ret);
	}

	pkg_emit_deinstall_finished(pkg);
	vec_foreach(pkg->message, i) {
		if (pkg->message.d[i]->type == PKG_MESSAGE_REMOVE) {
			if (message.len == 0) {
				sb_printf(&message, "Message from "
				    "%s-%s:\n", pkg->name, pkg->version);
			}
			sb_printf(&message, "%s\n", pkg->message.d[i]->str);
		}
	}
	if (pkg_has_message(pkg) && message.len != 0)
		pkg_emit_message(sb_str(&message));
	sb_fini(&message);

	ret = pkgdb_unregister_pkg(db, pkg->id);
	if (ret != EPKG_OK)
		return ret;

	/*
	 * Extended attributes belong to the installed instance: drop them.
	 * Local (user) attributes survive an upgrade but not a removal.
	 */
	pkgdb_attr_purge(db, pkg->name);
	if (rpkg == NULL && (flags & PKG_DELETE_UPGRADE) == 0)
		pkgdb_local_purge(db, pkg->name);

	return (cancel ? EPKG_CANCEL : ret);
}

/*
 * Both paths are directories ending with a slash: tell whether parent is one
 * of the ancestors of dir, or dir itself.
 */
static bool
dir_is_parent(const char *parent, const char *dir)
{
	return (strncmp(parent, dir, strlen(parent)) == 0);
}

void
pkg_add_dir_to_del(struct pkg *pkg, const char *file, const char *dir)
{
	struct pkg_dir_to_del entry;
	char path[MAXPATHLEN];
	const char *prefix;
	char *tmp;
	size_t len, prefix_len;

	if (strlcpy(path, file != NULL ? file : dir, sizeof(path)) >=
	    sizeof(path)) {
		pkg_emit_error("Path too long, not scheduling the removal of a "
		    "directory below '%.64s'", file != NULL ? file : dir);
		return;
	}

	if (file != NULL) {
		tmp = strrchr(path, '/');
		if (tmp == NULL)
			return;
		tmp[1] = '\0';
	}

	len = strlen(path);
	if (len > 0 && path[len - 1] != '/' && len < sizeof(path) - 1) {
		path[len] = '/';
		path[len + 1] = '\0';
		len++;
	}

	prefix = RELATIVE_PATH(pkg->prefix);
	prefix_len = strlen(prefix);
	while (prefix_len > 0 && prefix[prefix_len - 1] == '/')
		prefix_len--;

	entry.path = xstrdup(path);
	entry.under_prefix = (strncmp(prefix, RELATIVE_PATH(path), prefix_len) ==
	    0 && RELATIVE_PATH(path)[prefix_len] == '/');
	vec_push(&pkg->dir_to_del, entry);
}


/*
 * Clear the flags which prevent the removal of path.  When drop_all is set
 * every flag is cleared, otherwise the others are preserved.
 */
static void
clear_blocking_flags(struct pkg *pkg __unused, const char *path __unused,
    bool drop_all __unused)
{
#ifdef HAVE_STRUCT_STAT_ST_FLAGS
	struct stat st;
	u_long flags;
#if !defined(HAVE_CHFLAGSAT)
	int fd;
#endif

	if (fstatat(pkg->rootfd, path, &st, AT_SYMLINK_NOFOLLOW) == -1)
		return;
	if ((st.st_flags & NOCHANGESFLAGS) == 0)
		return;

	flags = drop_all ? 0 : (st.st_flags & ~NOCHANGESFLAGS);
#ifdef HAVE_CHFLAGSAT
	if (chflagsat(pkg->rootfd, path, flags, AT_SYMLINK_NOFOLLOW) == -1)
		pkg_debug(1, "Unable to clear the flags of '%s'", path);
#else
	fd = openat(pkg->rootfd, path, O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return;
	if (fchflags(fd, flags) == -1)
		pkg_debug(1, "Unable to clear the flags of '%s'", path);
	close(fd);
#endif
#endif
}

static int
dir_to_del_cmp(const void *a, const void *b)
{
	const struct pkg_dir_to_del *da = a;
	const struct pkg_dir_to_del *db = b;

	/* deepest first: rmdir_p() does not walk up the parents of the
	 * directories out of the prefix, they have to be removed before
	 * their own parents */
	return (strcmp(db->path, da->path));
}

/*
 * Only the deepest directories have to be removed: rmdir_p() walks up the
 * parents of the directory it removed, so queueing a parent as well would
 * either remove it twice or, when a child survives, make the removal of the
 * whole branch fail.  The directories out of the prefix are kept, rmdir_p()
 * does not walk up their parents.
 */
void
pkg_dir_to_del_prune(struct pkg *pkg)
{
	struct pkg_dir_to_del *entry, *last = NULL;
	size_t w = 0;

	/* nothing to sort nor to prune */
	if (pkg->dir_to_del.len < 2)
		return;

	qsort(pkg->dir_to_del.d, pkg->dir_to_del.len,
	    sizeof(struct pkg_dir_to_del), dir_to_del_cmp);

	for (size_t i = 0; i < pkg->dir_to_del.len; i++) {
		entry = &pkg->dir_to_del.d[i];

		/* a queued descendant already covers this ancestor */
		if (entry->under_prefix && last != NULL &&
		    dir_is_parent(entry->path, last->path)) {
			free(entry->path);
			continue;
		}

		pkg->dir_to_del.d[w] = *entry;
		if (entry->under_prefix)
			last = &pkg->dir_to_del.d[w];
		w++;
	}
	pkg->dir_to_del.len = w;
}

static void
rmdir_p(struct pkgdb *db, struct pkg *pkg, char *dir, const char *prefix_r)
{
	char *tmp;
	int64_t cnt;
	char fullpath[MAXPATHLEN];
	char rdir[MAXPATHLEN];
	size_t len;

	len = strlen(dir) + 1;
	if (len >= sizeof(fullpath)) {
		pkg_emit_error("Path too long, not removing '%.64s'", dir);
		return;
	}
	snprintf(fullpath, sizeof(fullpath), "/%s", dir);
	while (len > 1 && fullpath[len - 1] == '/')
		fullpath[--len] = '\0';
	if (pkgdb_is_dir_used(db, pkg, fullpath, &cnt) != EPKG_OK)
		return;

	pkg_debug(1, "Number of packages owning the directory '%s': %d",
	    fullpath, (int)cnt);
	/*
	 * At this moment, the package we are removing has already been removed
	 * from the local database, so if anything else is owning the directory,
	 * that is another package, meaning only remove the directory if cnt == 0
	 */
	if (cnt > 0)
		return;

	if (STREQ(prefix_r, fullpath + 1))
		return;

	if (pkg_resolve_beneath(pkg->rootfd, dir, rdir, sizeof(rdir)) != EPKG_OK)
		return;
	dir = rdir;

	pkg_debug(1, "removing directory %s", fullpath);
	clear_blocking_flags(pkg, dir, true);

	if (unlinkat(pkg->rootfd, dir, AT_REMOVEDIR) == -1) {
		if (errno != ENOTEMPTY && errno != EBUSY)
			pkg_emit_errno("unlinkat", dir);
		/* If the directory was already removed by a bogus script, continue removing parents */
		if (errno != ENOENT)
			return;
	}

	/* No recursivity for packages out of the prefix */
	if (strncmp(prefix_r, dir, strlen(prefix_r)) != 0)
		return;

	/* remove the trailing '/' */
	tmp = strrchr(dir, '/');
	if (tmp == NULL)
		return;
	if (tmp == dir)
		return;

	tmp[0] = '\0';
	tmp = strrchr(dir, '/');
	if (tmp == NULL)
		return;

	tmp[1] = '\0';

	rmdir_p(db, pkg, dir, prefix_r);
}

static void
pkg_effective_rmdir(struct pkgdb *db, struct pkg *pkg)
{
	char prefix_r[MAXPATHLEN];

	snprintf(prefix_r, sizeof(prefix_r), "%s", RELATIVE_PATH(pkg->prefix));
	pkg_dir_to_del_prune(pkg);

	vec_foreach(pkg->dir_to_del, i) {
		rmdir_p(db, pkg, pkg->dir_to_del.d[i].path, prefix_r);
	}
}

void
pkg_delete_file(struct pkg *pkg, struct pkg_file *file)
{
	const char *path;
	const char *prefix_rel;
	char rpath[MAXPATHLEN];
	size_t len;

	if (pkg_open_root_fd(pkg) != EPKG_OK)
		return;

	path = RELATIVE_PATH(file->path);
	prefix_rel = RELATIVE_PATH(pkg->prefix);
	len = strlen(prefix_rel);
	while (len > 0 && prefix_rel[len - 1] == '/')
		len--;

	if (pkg_resolve_beneath(pkg->rootfd, path, rpath, sizeof(rpath)) != EPKG_OK)
		return;
	path = rpath;

	clear_blocking_flags(pkg, path, false);
	pkg_debug(1, "Deleting file: '%s'", path);
	if (unlinkat(pkg->rootfd, path, 0) == -1) {
		if (errno == ENOENT)
			pkg_emit_file_missing(pkg, file);
		else
			pkg_emit_errno("unlinkat", path);
		return;
	}

	/* do not bother about directories not in prefix */
	if ((strncmp(prefix_rel, path, len) == 0) && path[len] == '/')
		pkg_add_dir_to_del(pkg, path, NULL);
}

/*
 * Handle a special case: the package is to be upgraded but is being deleted
 * temporarily to handle a file path conflict.  In this situation we shouldn't
 * remove configuration files.  For now, keep them if the replacement package
 * contains a configuration file at the same path.
 *
 * A configuration file another package of the transaction takes over is kept
 * as well, to be merged into the version of its new package.
 */
static bool
pkg_delete_skip_config(struct pkg *pkg, struct pkg *rpkg, struct pkg_file *file,
    int flags)
{
	if (pkg_get_config_file(pkg, file->path) == NULL)
		return (false);
	if (hash_get_value(ctx.moved_config_files, file->path) != NULL)
		return (true);
	if ((flags & PKG_DELETE_UPGRADE) == 0)
		return (false);
	if (pkg_get_config_file(rpkg, file->path) == NULL)
		return (false);
	return (true);
}

int
pkg_delete_files(struct pkgdb *db, struct pkg *pkg, struct pkg *rpkg, int flags,
    struct triggers *t)
{
	struct pkg_file	*file = NULL;
	int		nfiles, cur_file = 0;
	int		retcode = EPKG_OK;

	nfiles = pkg->files.len;
	if (nfiles == 0)
		return (EPKG_OK);

	pkg_emit_delete_files_begin(pkg);
	pkg_emit_progress_start(NULL);

	while (pkg_files(pkg, &file) == EPKG_OK) {
		if (pkg_delete_skip_config(pkg, rpkg, file, flags))
			continue;
		if ((flags & PKG_DELETE_UPGRADE) != 0)
			pkg_maybe_backup_library(db, pkg, file->path);
		append_touched_file(file->path);
		if (pkg_emit_progress_tick(cur_file++, nfiles))
			retcode = EPKG_CANCEL;
		trigger_is_it_a_cleanup(t, file->path);
		pkg_delete_file(pkg, file);
	}

	pkg_emit_progress_tick(nfiles, nfiles);
	pkg_emit_delete_files_finished(pkg);

	return (retcode);
}

void
pkg_delete_dir(struct pkg *pkg, struct pkg_dir *dir)
{
	const char *path;
	const char *prefix_rel;
	size_t len;

	if (pkg_open_root_fd(pkg) != EPKG_OK)
		return;

	path = RELATIVE_PATH(dir->path);
	prefix_rel = RELATIVE_PATH(pkg->prefix);
	len = strlen(prefix_rel);
	while (len > 0 && prefix_rel[len - 1] == '/')
		len--;

	pkg_add_dir_to_del(pkg, NULL, path);
}

int
pkg_delete_dirs(__unused struct pkgdb *db, struct pkg *pkg, struct pkg *new)
{
	struct pkg_dir	*dir;

	/*
	 * The dirs vector is sorted ascending by path.  Iterate it in
	 * reverse so that subdirectories are queued for removal before
	 * their parents: out-of-prefix @dir trees (e.g. /var/db/foo)
	 * are not pruned recursively by rmdir_p, so a parent processed
	 * before its children would fail with ENOTEMPTY and be left
	 * behind as a leftover directory.
	 */
	vec_rforeach(pkg->dirs, i) {
		dir = &pkg->dirs.d[i];
		if (new != NULL && pkg_has_dir(new, dir->path))
			continue;
		pkg_delete_dir(pkg, dir);
	}

	pkg_effective_rmdir(db, pkg);

	return (EPKG_OK);
}
