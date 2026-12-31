/*
 * Copyright (c) 2021 Baptiste Daroussin <bapt@FreeBSD.org>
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

#include <sys/resource.h>

#include <atf-c.h>
#include <archive.h>
#include <signal.h>
#include <pkg.h>
#include <private/pkg.h>
#include <private/packing.h>
#include <pkg_config.h>

ATF_TC_WITHOUT_HEAD(packing_format_from_string);
ATF_TC_WITHOUT_HEAD(packing_format_to_string);
ATF_TC_WITHOUT_HEAD(packing_format_is_valid);
ATF_TC_WITHOUT_HEAD(packing_set_format);
ATF_TC_WITHOUT_HEAD(packing_write_error);

ATF_TC_BODY(packing_format_from_string, tc)
{
	ATF_REQUIRE_EQ(packing_format_from_string(NULL), DEFAULT_COMPRESSION);
	ATF_REQUIRE_EQ(packing_format_from_string("tzst"), TZS);
	ATF_REQUIRE_EQ(packing_format_from_string("txz"), TXZ);
	ATF_REQUIRE_EQ(packing_format_from_string("tbz"), TBZ);
	ATF_REQUIRE_EQ(packing_format_from_string("tgz"), TGZ);
	ATF_REQUIRE_EQ(packing_format_from_string("tar"), TAR);
	ATF_REQUIRE_EQ(packing_format_from_string("czst"), CZS);
	ATF_REQUIRE_EQ(packing_format_from_string("cxz"), CXZ);
	ATF_REQUIRE_EQ(packing_format_from_string("cbz"), CBZ);
	ATF_REQUIRE_EQ(packing_format_from_string("cgz"), CGZ);
	ATF_REQUIRE_EQ(packing_format_from_string("cpio"), CPIO);
	ATF_REQUIRE_EQ(packing_format_from_string("plop"), TXZ);
}

ATF_TC_BODY(packing_format_to_string, tc)
{
	ATF_REQUIRE_EQ(packing_format_to_string(27), NULL);
	ATF_REQUIRE_STREQ(packing_format_to_string(TZS), "tzst");
	ATF_REQUIRE_STREQ(packing_format_to_string(TXZ), "txz");
	ATF_REQUIRE_STREQ(packing_format_to_string(TBZ), "tbz");
	ATF_REQUIRE_STREQ(packing_format_to_string(TGZ), "tgz");
	ATF_REQUIRE_STREQ(packing_format_to_string(TAR), "tar");
	ATF_REQUIRE_STREQ(packing_format_to_string(CZS), "czst");
	ATF_REQUIRE_STREQ(packing_format_to_string(CXZ), "cxz");
	ATF_REQUIRE_STREQ(packing_format_to_string(CBZ), "cbz");
	ATF_REQUIRE_STREQ(packing_format_to_string(CGZ), "cgz");
	ATF_REQUIRE_STREQ(packing_format_to_string(CPIO), "cpio");
}

ATF_TC_BODY(packing_format_is_valid, tc)
{
	ATF_REQUIRE_EQ(packing_is_valid_format("pkg"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("tzst"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("txz"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("tbz"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("tgz"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("tar"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("czst"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("cxz"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("cbz"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("cgz"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("cpio"), true);
	ATF_REQUIRE_EQ(packing_is_valid_format("deb"), false);
	ATF_REQUIRE_EQ(packing_is_valid_format(NULL), false);
}

ATF_TC_BODY(packing_set_format, tc)
{
	struct archive *a = archive_write_new();
	ATF_CHECK(a != NULL);

#if defined(HAVE_ARCHIVE_WRITE_ADD_FILTER_ZSTD) && __FreeBSD_version >= 1300000
	ATF_REQUIRE_STREQ(packing_set_format(a, TZS, -1, -1), "tzst");
#endif
	ATF_REQUIRE_STREQ(packing_set_format(a, TXZ, -1, -1), "txz");
	ATF_REQUIRE_STREQ(packing_set_format(a, TBZ, -1, -1), "tbz");
	ATF_REQUIRE_STREQ(packing_set_format(a, TGZ, -1, -1), "tgz");
	ATF_REQUIRE_STREQ(packing_set_format(a, TAR, -1, -1), "tar");
#if defined(HAVE_ARCHIVE_WRITE_ADD_FILTER_ZSTD) && __FreeBSD_version >= 1300000
	ATF_REQUIRE_STREQ(packing_set_format(a, CZS, -1, -1), "czst");
#endif
	ATF_REQUIRE_STREQ(packing_set_format(a, CXZ, -1, -1), "cxz");
	ATF_REQUIRE_STREQ(packing_set_format(a, CBZ, -1, -1), "cbz");
	ATF_REQUIRE_STREQ(packing_set_format(a, CGZ, -1, -1), "cgz");
	ATF_REQUIRE_STREQ(packing_set_format(a, CPIO, -1, -1), "cpio");
	ATF_REQUIRE_EQ(packing_set_format(a, 28, -1, -1), NULL);

	/* compression min */
#if defined(HAVE_ARCHIVE_WRITE_ADD_FILTER_ZSTD) && __FreeBSD_version >= 1300000
	ATF_REQUIRE_STREQ(packing_set_format(a, TZS, INT_MIN, -1), "tzst");
#endif
	ATF_REQUIRE_STREQ(packing_set_format(a, TXZ, INT_MIN, -1), "txz");
	ATF_REQUIRE_STREQ(packing_set_format(a, TBZ, INT_MIN, -1), "tbz");
	ATF_REQUIRE_STREQ(packing_set_format(a, TGZ, INT_MIN, -1), "tgz");
	ATF_REQUIRE_STREQ(packing_set_format(a, TAR, INT_MIN, -1), "tar");
#if defined(HAVE_ARCHIVE_WRITE_ADD_FILTER_ZSTD) && __FreeBSD_version >= 1300000
	ATF_REQUIRE_STREQ(packing_set_format(a, CZS, INT_MIN, -1), "czst");
#endif
	ATF_REQUIRE_STREQ(packing_set_format(a, CXZ, INT_MIN, -1), "cxz");
	ATF_REQUIRE_STREQ(packing_set_format(a, CBZ, INT_MIN, -1), "cbz");
	ATF_REQUIRE_STREQ(packing_set_format(a, CGZ, INT_MIN, -1), "cgz");
	ATF_REQUIRE_STREQ(packing_set_format(a, CPIO, INT_MIN, -1), "cpio");
	ATF_REQUIRE_EQ(packing_set_format(a, 28, INT_MIN, -1), NULL);

	/* compression max */
#if defined(HAVE_ARCHIVE_WRITE_ADD_FILTER_ZSTD) && __FreeBSD_version >= 1300000
	ATF_REQUIRE_STREQ(packing_set_format(a, TZS, INT_MAX, -1), "tzst");
#endif
	ATF_REQUIRE_STREQ(packing_set_format(a, TXZ, INT_MAX, -1), "txz");
	ATF_REQUIRE_STREQ(packing_set_format(a, TBZ, INT_MAX, -1), "tbz");
	ATF_REQUIRE_STREQ(packing_set_format(a, TGZ, INT_MAX, -1), "tgz");
	ATF_REQUIRE_STREQ(packing_set_format(a, TAR, INT_MAX, -1), "tar");
#if defined(HAVE_ARCHIVE_WRITE_ADD_FILTER_ZSTD) && __FreeBSD_version >= 1300000
	ATF_REQUIRE_STREQ(packing_set_format(a, CZS, INT_MAX, -1), "czst");
#endif
	ATF_REQUIRE_STREQ(packing_set_format(a, CXZ, INT_MAX, -1), "cxz");
	ATF_REQUIRE_STREQ(packing_set_format(a, CBZ, INT_MAX, -1), "cbz");
	ATF_REQUIRE_STREQ(packing_set_format(a, CGZ, INT_MAX, -1), "cgz");
	ATF_REQUIRE_STREQ(packing_set_format(a, CPIO, INT_MAX, -1), "cpio");
	ATF_REQUIRE_EQ(packing_set_format(a, 28, INT_MAX, -1), NULL);
	archive_write_free(a);
}

ATF_TC_BODY(packing_write_error, tc)
{
	struct rlimit saved, small;
	struct packing *pack;
	char path[MAXPATHLEN], *buf;
	const size_t len = 1024 * 1024;

	ATF_REQUIRE_EQ(getrlimit(RLIMIT_FSIZE, &saved), 0);
	signal(SIGXFSZ, SIG_IGN);
	small.rlim_cur = 4096;
	small.rlim_max = saved.rlim_max;
	ATF_REQUIRE_EQ(setrlimit(RLIMIT_FSIZE, &small), 0);

	snprintf(path, sizeof(path), "%s/packing_write_error",
	    getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	ATF_REQUIRE_EQ(packing_init(&pack, path, TAR, 0, 1, (time_t)-1, true),
	    EPKG_OK);

	buf = calloc(1, len);
	ATF_REQUIRE(buf != NULL);
	ATF_CHECK_EQ(packing_append_buffer(pack, buf, "data", (int)len),
	    EPKG_FATAL);
	ATF_CHECK_EQ(packing_finish(pack), EPKG_FATAL);

	free(buf);
	ATF_REQUIRE_EQ(setrlimit(RLIMIT_FSIZE, &saved), 0);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, packing_format_from_string);
	ATF_TP_ADD_TC(tp, packing_format_to_string);
	ATF_TP_ADD_TC(tp, packing_format_is_valid);
	ATF_TP_ADD_TC(tp, packing_set_format);
	ATF_TP_ADD_TC(tp, packing_write_error);

	return (atf_no_error());
}
