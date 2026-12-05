/*-
 * Copyright (c) 2026 Baptiste Daroussin <bapt@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/types.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <atf-c.h>

#include "pkg.h"
#include "private/pkg.h"
#include "private/filesdb.h"

static const char listing[] = ""
	"0 /usr/local/lib\n"
	"0 /usr/local/share\n"
	"\n"
	"bar 2.0\n"
	">0\n"
	"libbar.so\n"
	"\n"
	"foo 1.0\n"
	">1\n"
	"a.txt\n"
	"b.txt\n"
	"\n"
	"baz 3.0\n"
	">1\n"
	"a.txt\n"
	"\n";

static int
raw_file(const char *content, size_t len)
{
	FILE *f;
	int fd;

	f = tmpfile();
	if (f == NULL)
		return (-1);
	fwrite(content, 1, len, f);
	fflush(f);
	rewind(f);
	fd = dup(fileno(f));
	fclose(f);

	return (fd);
}

static int
pack(const char *content, size_t len, int *outfd)
{
	FILE *f;
	int listfd;

	f = tmpfile();
	if (f == NULL)
		return (-1);
	fwrite(content, 1, len, f);
	fflush(f);
	listfd = dup(fileno(f));
	fclose(f);

	f = tmpfile();
	if (f == NULL) {
		close(listfd);
		return (-1);
	}
	if (pkg_filesdb_pack(listfd, fileno(f)) != EPKG_OK) {
		close(listfd);
		fclose(f);
		return (-1);
	}
	close(listfd);

	/* hand the file back, rewound */
	if (fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return (-1);
	}
	*outfd = dup(fileno(f));
	fclose(f);

	return (0);
}

ATF_TC_WITHOUT_HEAD(lookup);
ATF_TC_BODY(lookup, tc)
{
	struct pkg_filesdb *fdb;
	const char **names, **versions;
	size_t n;
	int fd;

	ATF_REQUIRE(pack(listing, sizeof(listing) - 1, &fd) == 0);
	fdb = pkg_filesdb_open(fd);
	ATF_REQUIRE(fdb != NULL);

	n = pkg_filesdb_lookup(fdb, "/usr/local/share/a.txt", &names, &versions);
	ATF_REQUIRE_EQ(n, 2);
	/* The two providers may come back in any order */
	ATF_REQUIRE((STREQ(names[0], "foo") && STREQ(names[1], "baz")) ||
	    (STREQ(names[0], "baz") && STREQ(names[1], "foo")));

	n = pkg_filesdb_lookup(fdb, "/usr/local/lib/libbar.so", &names,
	    &versions);
	ATF_REQUIRE_EQ(n, 1);
	ATF_REQUIRE_STREQ(names[0], "bar");
	ATF_REQUIRE_STREQ(versions[0], "2.0");

	ATF_REQUIRE_EQ(pkg_filesdb_lookup(fdb, "/usr/local/share/nope",
	    &names, &versions), 0);
	ATF_REQUIRE_EQ(pkg_filesdb_lookup(fdb, "/usr/local/share/a.txt.bak",
	    &names, &versions), 0);

	pkg_filesdb_free(fdb);
	close(fd);
}

static int
count_cb(const char *path, const char *name, const char *version, void *ud)
{
	size_t *count = ud;

	ATF_REQUIRE(path[0] == '/');
	ATF_REQUIRE(name != NULL);
	ATF_REQUIRE(version != NULL);
	(*count)++;

	return (0);
}

ATF_TC_WITHOUT_HEAD(foreach);
ATF_TC_BODY(foreach, tc)
{
	struct pkg_filesdb *fdb;
	size_t count = 0;
	int fd;

	ATF_REQUIRE(pack(listing, sizeof(listing) - 1, &fd) == 0);
	fdb = pkg_filesdb_open(fd);
	ATF_REQUIRE(fdb != NULL);

	pkg_filesdb_foreach(fdb, count_cb, &count);
	ATF_REQUIRE_EQ(count, 4);

	pkg_filesdb_free(fdb);
	close(fd);
}

ATF_TC_WITHOUT_HEAD(not_a_filesdb);
ATF_TC_BODY(not_a_filesdb, tc)
{
	int fd;

	fd = raw_file("not a listing\n", 15);
	ATF_REQUIRE(fd >= 0);
	ATF_REQUIRE(pkg_filesdb_open(fd) == NULL);
	close(fd);
}



ATF_TC_WITHOUT_HEAD(empty_listing);
ATF_TC_BODY(empty_listing, tc)
{
	struct pkg_filesdb *fdb;
	const char **names, **versions;
	size_t count = 0;
	int fd;

	ATF_REQUIRE(pack("", 0, &fd) == 0);
	fdb = pkg_filesdb_open(fd);
	ATF_REQUIRE(fdb != NULL);

	ATF_REQUIRE_EQ(pkg_filesdb_lookup(fdb, "/usr/local/bin/x", &names,
	    &versions), 0);
	pkg_filesdb_foreach(fdb, count_cb, &count);
	ATF_REQUIRE_EQ(count, 0);

	pkg_filesdb_free(fdb);
	close(fd);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, lookup);
	ATF_TP_ADD_TC(tp, foreach);
	ATF_TP_ADD_TC(tp, not_a_filesdb);
	ATF_TP_ADD_TC(tp, empty_listing);

	return (atf_no_error());
}
