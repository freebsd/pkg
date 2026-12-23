/*-
 * Copyright (c) 2015-2022 Baptiste Daroussin <bapt@FreeBSD.org>
 *~
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer
 *    in this position and unchanged.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *~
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

#include <atf-c.h>
#include <err.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <pkg.h>
#include <private/pkg.h>

ATF_TC_WITHOUT_HEAD(check_symlinks);
ATF_TC_WITHOUT_HEAD(check_pkg);
ATF_TC_WITHOUT_HEAD(check_pkg_symlink);
ATF_TC_WITHOUT_HEAD(check_types);
ATF_TC_WITHOUT_HEAD(check_validity);
ATF_TC_WITHOUT_HEAD(check_zbase32);
ATF_TC_WITHOUT_HEAD(check_hex);
ATF_TC_WITHOUT_HEAD(check_sha512);
ATF_TC_WITHOUT_HEAD(check_unreadable);

ATF_TC_BODY(check_validity, tc)
{
	ATF_REQUIRE_EQ(pkg_checksum_is_valid("mehe", 2), false);
	ATF_REQUIRE_EQ(pkg_checksum_is_valid("mehe", 4), false);
	ATF_REQUIRE_EQ(pkg_checksum_is_valid("m$he", 4), false);
	ATF_REQUIRE_EQ(pkg_checksum_is_valid("2$166004b891d84ee8d263e4fe1ddc3be09a11a053bf8f6c3804bad6ca3248c332d", 66), false);
	ATF_REQUIRE_EQ(pkg_checksum_is_valid("2$42$66004b891d84ee8d263e4fe1ddc3be09a11a053bf8f6c3804bad6ca3248c332d", 66), false);
	ATF_REQUIRE_EQ(pkg_checksum_is_valid("2$1$66004b891d84ee8d263e4fe1ddc3be09a11a053bf8f6c3804bad6ca3248c332d", 66), true);
}

ATF_TC_BODY(check_types, tc)
{
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("sha256_base32"), PKG_HASH_TYPE_SHA256_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("sha256_hex"), PKG_HASH_TYPE_SHA256_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("blake2_base32"), PKG_HASH_TYPE_BLAKE2_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("sha256_raw"), PKG_HASH_TYPE_SHA256_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("blake2_raw"), PKG_HASH_TYPE_BLAKE2_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("blake2s_base32"), PKG_HASH_TYPE_BLAKE2S_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("blake2s_raw"), PKG_HASH_TYPE_BLAKE2S_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("sha512_base32"), PKG_HASH_TYPE_SHA512_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("sha512_hex"), PKG_HASH_TYPE_SHA512_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("sha512_raw"), PKG_HASH_TYPE_SHA512_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("blake2_hex"), PKG_HASH_TYPE_BLAKE2_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("blake2s_hex"), PKG_HASH_TYPE_BLAKE2S_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("sha256_zbase32"), PKG_HASH_TYPE_SHA256_ZBASE32);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("blake2_zbase32"), PKG_HASH_TYPE_BLAKE2_ZBASE32);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("blake2s_zbase32"), PKG_HASH_TYPE_BLAKE2S_ZBASE32);
	ATF_REQUIRE_EQ(pkg_checksum_type_from_string("plop"), PKG_HASH_TYPE_UNKNOWN);

	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$0$", 0), PKG_HASH_TYPE_SHA256_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$1$", 0), PKG_HASH_TYPE_SHA256_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$2$", 0), PKG_HASH_TYPE_BLAKE2_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$3$", 0), PKG_HASH_TYPE_SHA256_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$4$", 0), PKG_HASH_TYPE_BLAKE2_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$5$", 0), PKG_HASH_TYPE_BLAKE2S_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$6$", 0), PKG_HASH_TYPE_BLAKE2S_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$7$", 0), PKG_HASH_TYPE_SHA512_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$8$", 0), PKG_HASH_TYPE_SHA512_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$9$", 0), PKG_HASH_TYPE_SHA512_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$10$", 0), PKG_HASH_TYPE_BLAKE2_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$11$", 0), PKG_HASH_TYPE_BLAKE2S_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$12$", 0), PKG_HASH_TYPE_SHA256_ZBASE32);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$13$", 0), PKG_HASH_TYPE_BLAKE2_ZBASE32);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$14$", 0), PKG_HASH_TYPE_BLAKE2S_ZBASE32);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("0$42$", 0), PKG_HASH_TYPE_UNKNOWN);
	ATF_REQUIRE_EQ(pkg_checksum_get_type("", 0), PKG_HASH_TYPE_UNKNOWN);

	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("0$", 0), PKG_HASH_TYPE_SHA256_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("1$", 0), PKG_HASH_TYPE_SHA256_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("2$", 0), PKG_HASH_TYPE_BLAKE2_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("3$", 0), PKG_HASH_TYPE_SHA256_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("4$", 0), PKG_HASH_TYPE_BLAKE2_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("5$", 0), PKG_HASH_TYPE_BLAKE2S_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("6$", 0), PKG_HASH_TYPE_BLAKE2S_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("7$", 0), PKG_HASH_TYPE_SHA512_BASE32);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("8$", 0), PKG_HASH_TYPE_SHA512_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("9$", 0), PKG_HASH_TYPE_SHA512_RAW);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("10$", 0), PKG_HASH_TYPE_BLAKE2_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("11$", 0), PKG_HASH_TYPE_BLAKE2S_HEX);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("12$", 0), PKG_HASH_TYPE_SHA256_ZBASE32);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("13$", 0), PKG_HASH_TYPE_BLAKE2_ZBASE32);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("14$", 0), PKG_HASH_TYPE_BLAKE2S_ZBASE32);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("42$", 0), PKG_HASH_TYPE_UNKNOWN);
	ATF_REQUIRE_EQ(pkg_checksum_file_get_type("", 0), PKG_HASH_TYPE_UNKNOWN);
}

ATF_TC_BODY(check_symlinks, tc)
{
	char *sum;

	ATF_REQUIRE_EQ(symlink("foo", "bar"), 0);

	sum = pkg_checksum_symlink("bar", PKG_HASH_TYPE_SHA256_HEX);
	ATF_REQUIRE_STREQ(sum, "2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae");

	ATF_CHECK(pkg_checksum_validate_file("bar", "2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae") == 0);
	free(sum);

	sum = pkg_checksum_generate_file("bar", PKG_HASH_TYPE_SHA256_HEX);
	ATF_REQUIRE_STREQ(sum, "1$2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae");
	free(sum);

	sum = pkg_checksum_generate_file("bar", PKG_HASH_TYPE_BLAKE2_BASE32);
	ATF_REQUIRE_STREQ(sum, "2$kgygnaah7wxsgn1wkuic4j78zq8dicmx53picmma99ogmkbd7k5nhuxr5xxemz6yzjab15oor3tjt7nupj8mh764y7kddbne7qw9agn");
	free(sum);
	sum = pkg_checksum_generate_file("bar", PKG_HASH_TYPE_BLAKE2S_BASE32);
	ATF_REQUIRE_STREQ(sum, "5$eoiiccdoiuz9acwfo7fxi6abnrfdtg81mz5ccx7tbg5ny9755g7y");
	free(sum);

	ATF_CHECK(pkg_checksum_validate_file("bar", "2$kgygnaah7wxsgn1wkuic4j78zq8dicmx53picmma99ogmkbd7k5nhuxr5xxemz6yzjab15oor3tjt7nupj8mh764y7kddbne7qw9agn") == 0);
	ATF_CHECK(pkg_checksum_validate_file("bar", "5$eoiiccdoiuz9acwfo7fxi6abnrfdtg81mz5ccx7tbg5ny9755g7y") == 0);
	ATF_CHECK(pkg_checksum_validate_file("bar", "1$2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae") == 0);
}

ATF_TC(check_files);

ATF_TC_HEAD(check_files, tc)
{
	atf_tc_set_md_var(tc, "descr", "testing checksums on files");
}

ATF_TC_BODY(check_files, tc)
{
	FILE *f;
	char *sum;

	f = fopen("foo", "w");
	fprintf(f, "bar\n");
	fclose(f);

	sum = pkg_checksum_file("foo", PKG_HASH_TYPE_SHA256_HEX);
	ATF_REQUIRE_STREQ(sum, "7d865e959b2466918c9863afca942d0fb89d7c9ac0c99bafc3749504ded97730");
	free(sum);

	ATF_CHECK(pkg_checksum_validate_file("foo", "7d865e959b2466918c9863afca942d0fb89d7c9ac0c99bafc3749504ded97730") == 0);

	sum=pkg_checksum_generate_file("foo", PKG_HASH_TYPE_SHA256_HEX);
	ATF_REQUIRE_STREQ(sum, "1$7d865e959b2466918c9863afca942d0fb89d7c9ac0c99bafc3749504ded97730");
	free(sum);

	sum=pkg_checksum_generate_file("foo", PKG_HASH_TYPE_SHA256_HEX);
	ATF_CHECK_MSG(pkg_checksum_validate_fileat(AT_FDCWD, "foo", "7d865e959b2466918c9863afca942d0fb89d7c9ac0c99bafc3749504ded97730") == 0, "pkg_checksum_validate_fileat failed (%d,%s)", errno, strerror(errno));
	free(sum);

	ATF_REQUIRE_EQ(pkg_checksum_generate_fileat(AT_FDCWD, "nonexistent", PKG_HASH_TYPE_BLAKE2_BASE32), NULL);

	ATF_REQUIRE_EQ(pkg_checksum_symlinkat(AT_FDCWD, "nonexistent", PKG_HASH_TYPE_BLAKE2_BASE32), NULL);
	ATF_REQUIRE_EQ(pkg_checksum_file("nonexistent", 42), NULL);
	ATF_REQUIRE_EQ(pkg_checksum_data("a", 1, 42), NULL);

	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_BLAKE2_BASE32);
	ATF_REQUIRE_STREQ(sum, "u3xsc8fhkf9ntjikcz3hcsg1h5n59yqmz8s483emc8gessm4qnpk7ikhgqcmmz98ci391sdx565bazeffh1djkzkep7j1qqgeawsc6y");
	free(sum);

	sum = pkg_checksum_file("foo", PKG_HASH_TYPE_BLAKE2_BASE32);
	ATF_REQUIRE_STREQ(sum, "gf8mcrnmm6p6hg6wa9xkfb98zo8g6nxu8z4q7s93boz8hzf5ogrsr4qgpsb7utd6speio3op18ocyrsa9ms8jj15byttiq7ofbih8gn");
	free(sum);

	sum = pkg_checksum_file("foo", PKG_HASH_TYPE_BLAKE2S_BASE32);
	ATF_REQUIRE_STREQ(sum, "dqi4rzroazhfbq4sd33ektsg3jjsrye7mc37ggsa9bt3mhxsyddy");
	free(sum);

}

ATF_TC_BODY(check_pkg, tc)
{
	static const struct {
		pkg_checksum_type_t type;
		const char *digest;
	} types[] = {
		/*
		 * The digests cover the arch, name, origin and vital fields
		 * of the package below, sorted by field name and concatenated
		 * without any separator.
		 */
		{ PKG_HASH_TYPE_SHA256_HEX, "2$1$c92e2953e828678424ea69eec32ee18b233fcbe3007c35fc7f742710f12b2d86" },
		{ PKG_HASH_TYPE_BLAKE2_BASE32, "2$2$cpshbd67gsbe1ds1rr17wya3onw5k75fpqeh1dj6ftpgizsiozd7tqkok3zhinzk3sp7dqk1unko7hzghx65m1o7nwhkgom6rbzno8y" },
		{ PKG_HASH_TYPE_BLAKE2S_BASE32, "2$5$ea9pqrut8o9q7oin9ddd5gxcx4j5a99negxmfxxrx1swih4n7gzb" },
		{ PKG_HASH_TYPE_BLAKE2_HEX, "2$10$ac591e86efc60624879584c84e01ce50d0adfa2ecd212e47f2253653afadf08e1e9d822a5f5ec555d9b63e9c925328d8f935fcf9bd24ec827265e0f2245c010f" },
		{ PKG_HASH_TYPE_BLAKE2S_HEX, "2$11$08ffe6c88c077ed761157f8cb1cd634fa78dff17c8bc55de234f5a5ab916dddc" },
		{ PKG_HASH_TYPE_SHA512_HEX, "2$8$123b0ab0d7227c969e129694cefbe00956554f2b0a24f8881b08410258113c0e61a8e6c3fe47a2fc37d8c197ff598af76fd90fc7723a82332cb1d9aba71e3194" },
		{ PKG_HASH_TYPE_SHA512_BASE32, "2$7$1aqwya64nb9cjxknsrf7h7dhjoiki8pfkyjoxrqdeeorycfnhtdngw4hds9xrt19zbsdhm6931nx9zf5xatf87eoubmn5cxi8i8ndkn" },
	};
	struct pkg *p = NULL;
	char *sum;
	size_t i;

	pkg_new(&p, PKG_INSTALLED);
	pkg_set(p, PKG_ATTR_NAME, "test");
	pkg_set(p, PKG_ATTR_ORIGIN, "origin");
	pkg_set(p, PKG_ATTR_ARCH, "*");

	sum = xcalloc(pkg_checksum_string_size(PKG_HASH_TYPE_SHA256_HEX), sizeof(char));
	ATF_REQUIRE_EQ(pkg_checksum_generate(NULL, sum, pkg_checksum_string_size(PKG_HASH_TYPE_SHA256_HEX), PKG_HASH_TYPE_SHA256_HEX, false, false, false), EPKG_FATAL);
	ATF_REQUIRE_EQ(pkg_checksum_generate(p, sum, pkg_checksum_string_size(PKG_HASH_TYPE_SHA256_HEX), 42, false, false, false), EPKG_FATAL);
	ATF_REQUIRE_EQ(pkg_checksum_generate(p, sum, 2, PKG_HASH_TYPE_SHA256_HEX, false, false, false), EPKG_FATAL);
	free(sum);

	/*
	 * The buffer is exactly the size pkg_checksum_string_size()
	 * advertises: a shorter one would silently drop the digest and
	 * keep only the version and type prefix.
	 */
	for (i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
		sum = xcalloc(pkg_checksum_string_size(types[i].type), sizeof(char));
		ATF_CHECK(pkg_checksum_generate(p, sum, pkg_checksum_string_size(types[i].type), types[i].type, false, false, false) == EPKG_OK);
		ATF_REQUIRE_STREQ(sum, types[i].digest);
		ATF_REQUIRE_EQ(pkg_checksum_get_type(sum, -1), types[i].type);
		free(sum);
	}

	pkg_free(p);
}

ATF_TC_BODY(check_pkg_symlink, tc)
{
	FILE *f;
	char *sum;

	f = fopen("foo", "w");
	fprintf(f, "bar\n");
	fclose(f);
	ATF_REQUIRE_EQ(symlink("foo", "foo.pkg"), 0);

	/* A package whose file is a symlink is the file it points to, not its name */
	sum = pkg_checksum_generate_package("foo.pkg", PKG_HASH_TYPE_SHA256_HEX);
	ATF_REQUIRE_STREQ(sum, "1$7d865e959b2466918c9863afca942d0fb89d7c9ac0c99bafc3749504ded97730");
	free(sum);
	ATF_CHECK(pkg_checksum_validate_package("foo.pkg", "1$7d865e959b2466918c9863afca942d0fb89d7c9ac0c99bafc3749504ded97730") == 0);
	ATF_CHECK(pkg_checksum_validate_package("foo.pkg", "1$2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae") != 0);

	ATF_REQUIRE_EQ(unlink("foo"), 0);
	ATF_CHECK_EQ(pkg_checksum_validate_package("foo.pkg", "1$7d865e959b2466918c9863afca942d0fb89d7c9ac0c99bafc3749504ded97730"), ENOENT);
}

ATF_TC_BODY(check_sha512, tc)
{
	FILE *f;
	char *sum;

	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_SHA512_HEX);
	ATF_REQUIRE_STREQ(sum, "1f40fc92da241694750979ee6cf582f2d5d7d28e18335de05abc54d0560e0f5302860c652bf08d560252aa5e74210546f369fbbbce8c12cfc7957b2652fe9a75");
	free(sum);

	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_SHA512_BASE32);
	ATF_REQUIRE_STREQ(sum, "9yoaxjk5rtfe34fb3u53s4mo1xixpj5taac4fommhfiypm3bxawryd1bf5ky9g4knowwkxtqbjbcw38p59q7cgknx6tm373r119i34b");
	free(sum);

	f = fopen("sha512file", "w");
	ATF_REQUIRE(f != NULL);
	fprintf(f, "bar\n");
	fclose(f);

	sum = pkg_checksum_generate_file("sha512file", PKG_HASH_TYPE_SHA512_HEX);
	ATF_REQUIRE_STREQ(sum, "8$cc06808cbbee0510331aa97974132e8dc296aeb795be229d064bae784b0a87a5cf4281d82e8c99271b75db2148f08a026c1a60ed9cabdb8cac6d24242dac4063");
	ATF_CHECK(pkg_checksum_validate_file("sha512file", sum) == 0);
	free(sum);

	sum = pkg_checksum_generate_file("sha512file", PKG_HASH_TYPE_SHA512_BASE32);
	ATF_REQUIRE_STREQ(sum, "7$csbyegqzqxbyt3edjp6ezjafpwopjz6siwxf1q4ym1mtzfjb8cj9cbfoasmaac6r5e7s7oyjoznfysjdym533iq5crm5g1orpbmbwtb");
	ATF_CHECK(pkg_checksum_validate_file("sha512file", sum) == 0);
	free(sum);
}

ATF_TC_BODY(check_unreadable, tc)
{
	pkg_checksum_type_t type;
	int fd;

	/* A directory can be opened but not read: every digest must fail */
	ATF_REQUIRE(mkdir("unreadable", 0755) == 0);
	fd = open("unreadable", O_RDONLY);
	ATF_REQUIRE(fd != -1);

	for (type = 0; type < PKG_HASH_TYPE_UNKNOWN; type++)
		ATF_CHECK(pkg_checksum_fd(fd, type) == NULL);

	close(fd);
	ATF_CHECK(pkg_checksum_file("unreadable", PKG_HASH_TYPE_BLAKE2_BASE32) == NULL);
	ATF_CHECK(pkg_checksum_file("unreadable", PKG_HASH_TYPE_SHA256_BASE32) == NULL);
}

ATF_TC_BODY(check_zbase32, tc)
{
	FILE *f;
	char *sum;

	/*
	 * Those are the digests of "a" encoded in standard z-base-32, as
	 * produced by any implementation of
	 * http://philzimmermann.com/docs/human-oriented-base-32-encoding.txt
	 */
	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_BLAKE2_ZBASE32);
	ATF_REQUIRE_STREQ(sum, "gc9hsuzbij6bnw4i7tuc7mrtx1f95yk567c84c147ocgj5q1ja4pmk9na4a5m5t9iuun95ma5xzaym3kozf3diniid41j8jubbjhsxy");
	free(sum);

	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_BLAKE2S_ZBASE32);
	ATF_REQUIRE_STREQ(sum, "jegtfgdueyadxospuqeroebso95ngx7sqqripabwuxkdrd9c84ey");
	free(sum);

	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_SHA256_ZBASE32);
	ATF_REQUIRE_STREQ(sum, "3kmanrskdq6hi6sngg33we6hjsuap59ant6rhhi3ob5amm9qjn7o");
	free(sum);

	/*
	 * The legacy *_BASE32 types must keep producing the checksums they
	 * always produced, they are stored in existing catalogs.
	 */
	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_BLAKE2_BASE32);
	ATF_REQUIRE_STREQ(sum, "u3xsc8fhkf9ntjikcz3hcsg1h5n59yqmz8s483emc8gessm4qnpk7ikhgqcmmz98ci391sdx565bazeffh1djkzkep7j1qqgeawsc6y");
	free(sum);

	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_BLAKE2S_BASE32);
	ATF_REQUIRE_STREQ(sum, "kkdrbcqqyncqdbz35rrtroag8w7819asumnpfoug5rifu8o76brb");
	free(sum);

	f = fopen("zbfile", "w");
	ATF_REQUIRE(f != NULL);
	fprintf(f, "bar\n");
	fclose(f);

	sum = pkg_checksum_generate_file("zbfile", PKG_HASH_TYPE_BLAKE2_ZBASE32);
	ATF_REQUIRE_STREQ(sum, "13$w4qcmnna3c5h9dp89y9imot9nhxq8tc5h7ipx5qxy8xcg5634yerzpbu3sdd7a9os4oowc5c6jyypngfx9c38rshy8nfozc8rik87dy");
	ATF_CHECK(pkg_checksum_validate_file("zbfile", sum) == 0);
	free(sum);
}

ATF_TC_BODY(check_hex, tc)
{
	FILE *f;
	char *sum;

	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_BLAKE2_HEX);
	ATF_REQUIRE_STREQ(sum, "333fcb4ee1aa7c115355ec66ceac917c8bfd815bf7587d325aec1864edd24e34d5abe2c6b1b5ee3face62fed78dbef802f2a85cb91d455a8f5249d330853cb3c");
	free(sum);

	sum = pkg_checksum_data("a", 0, PKG_HASH_TYPE_BLAKE2S_HEX);
	ATF_REQUIRE_STREQ(sum, "4a0d129873403037c2cd9b9048203687f6233fb6738956e0349bd4320fec3e90");
	free(sum);

	f = fopen("hexfile", "w");
	ATF_REQUIRE(f != NULL);
	fprintf(f, "bar\n");
	fclose(f);

	sum = pkg_checksum_generate_file("hexfile", PKG_HASH_TYPE_BLAKE2S_HEX);
	ATF_REQUIRE_STREQ(sum, "11$c3554d2e81f8f2129cb62367a4a23539254b00ea8be56e8cc53fc4bcf8b3600c");
	ATF_CHECK(pkg_checksum_validate_file("hexfile", sum) == 0);
	free(sum);
}

ATF_TP_ADD_TCS(tp)
{
	ATF_TP_ADD_TC(tp, check_symlinks);
	ATF_TP_ADD_TC(tp, check_files);
	ATF_TP_ADD_TC(tp, check_pkg);
	ATF_TP_ADD_TC(tp, check_pkg_symlink);
	ATF_TP_ADD_TC(tp, check_types);
	ATF_TP_ADD_TC(tp, check_validity);
	ATF_TP_ADD_TC(tp, check_zbase32);
	ATF_TP_ADD_TC(tp, check_hex);
	ATF_TP_ADD_TC(tp, check_sha512);
	ATF_TP_ADD_TC(tp, check_unreadable);

	return (atf_no_error());
}
