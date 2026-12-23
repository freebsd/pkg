#! /usr/bin/env atf-sh

. $(atf_get_srcdir)/test_environment.sh

tests_init \
	pkg_no_database \
	pkg_activate \
	pkg_local_file_readonly \
	pkg_wal_after_readonly \
	pkg_wal_readonly_sidecars \
	pkg_activate_wal_readonly \
	pkg_config_defaults \
	pkg_create_manifest_bad_syntax \
	pkg_repo_load_order \
	double_entry \
	bootstrap

pkg_no_database_body() {
        atf_skip_on Linux Test fails on Linux

	atf_check \
	    -o empty \
	    -e inline:"${PROGNAME}: package database non-existent\n" \
	    -s exit:1 \
	    env -i UBSAN_OPTIONS="${UBSAN_OPTIONS}" LSAN_OPTIONS="${LSAN_OPTIONS}" ASAN_OPTIONS="${ASAN_OPTIONS}" PATH="${PATH}" DYLD_LIBRARY_PATH="${DYLD_LIBRARY_PATH}" LD_LIBRARY_PATH="${LD_LIBRARY_PATH}" pkg -o PKG_DBDIR=/dev/null -N
}

pkg_activate_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1.0" "/usr/local"
	atf_check -o ignore pkg register -M test.ucl

	atf_check \
		-e match:"1 packages installed" \
		-s exit:0 \
		pkg -N
}

pkg_local_file_readonly_body() {
	test "$(id -u)" != 0 || atf_skip "root can always write to the database"

	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1
	atf_check pkg create -M test.ucl
	atf_check -o ignore \
	    pkg -o REPOS_DIR=/dev/null -o PKG_CACHEDIR="${TMPDIR}" \
	    install -Uy "${TMPDIR}/test-1.pkg"
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 2
	atf_check pkg create -M test.ucl

	chmod 444 local.sqlite
	atf_check -s exit:1 -o match:"test: " -e empty \
	    pkg -o REPOS_DIR=/dev/null -o PKG_CACHEDIR="${TMPDIR}" \
	    install -Un "${TMPDIR}/test-2.pkg"
	chmod 644 local.sqlite
	atf_check -o inline:"1\n" pkg query "%v" test
}

wal_readonly_setup() {
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1 /usr/local
	atf_check -o ignore pkg register -M test.ucl
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 2 /usr/local
	atf_check pkg create -M test.ucl

	# A read of the database made read-only leaves its WAL sidecars
	chmod 444 local.sqlite
	atf_check -o inline:"1\n" pkg query "%v" test
	chmod 644 local.sqlite
}

wal_readonly_install() {
	atf_check -o ignore -e empty -s exit:0 \
	    pkg -o REPOS_DIR=/dev/null -o PKG_CACHEDIR="${TMPDIR}" \
	    install -Uy "${TMPDIR}/test-2.pkg"
	atf_check -o inline:"2\n" pkg query "%v" test
}

# The sidecars must not get the read-only mode of the database: the
# first write once the database is writable again must work.
pkg_wal_after_readonly_body() {
	test "$(id -u)" != 0 || atf_skip "root can always write to the database"
	wal_readonly_setup
	atf_check -o match:"^-rw" ls -l local.sqlite-shm
	wal_readonly_install
}

# Read-only sidecars left behind by an older pkg(8) are repaired
pkg_wal_readonly_sidecars_body() {
	test "$(id -u)" != 0 || atf_skip "root can always write to the database"
	wal_readonly_setup
	chmod 444 local.sqlite-wal local.sqlite-shm
	wal_readonly_install
	atf_check -o match:"^-rw" ls -l local.sqlite-shm
}

pkg_activate_wal_readonly_body() {
	# Reproduce issue #2620: pkg -N fails for regular users when
	# the database is in WAL journal mode (set by root's pkg upgrade)
	# because SQLite needs to create -shm/-wal sidecar files.
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1.0" "/usr/local"
	atf_check -o ignore pkg register -M test.ucl

	# After pkg register the DB is in WAL mode.
	# Remove sidecar files and make DB read-only to simulate
	# a regular user without write access.
	rm -f local.sqlite-shm local.sqlite-wal
	chmod 444 local.sqlite

	atf_check \
		-e match:"1 packages installed" \
		-s exit:0 \
		pkg -N

	# Restore for cleanup
	chmod 644 local.sqlite
}

pkg_config_defaults_body()
{
	atf_check \
	    -o match:'^ *PKG_DBDIR = "/var/db/pkg";$' \
	    -o match:'^ *PKG_CACHEDIR = "/var/cache/pkg";$' \
	    -o match:'^ *PORTSDIR = "/usr/d?ports";$' \
	    -o match:'^ *HANDLE_RC_SCRIPTS = false;$' \
	    -o match:'^ *DEFAULT_ALWAYS_YES = false;$' \
	    -o match:'^ *ASSUME_ALWAYS_YES = false;$' \
	    -o match:'^ *PLIST_KEYWORDS_DIR = "";$' \
	    -o match:'^ *SYSLOG = true;$' \
	    -o match:'^ *ABI = "[a-zA-Z0-9]+:[a-z\.A-Z0-9]+:[a-zA-Z0-9_]+";$'\
	    -o match:'^ *DEVELOPER_MODE = false;$' \
	    -o match:'^ *VULNXML_SITE = "https://vuxml.freebsd.org/freebsd/vuln.xml.xz";$' \
	    -o match:'^ *FETCH_RETRY = 3;$' \
	    -o match:'^ *PKG_PLUGINS_DIR = ".*lib/pkg/";$' \
	    -o match:'^ *PKG_ENABLE_PLUGINS = true;$' \
	    -o match:'^ *DEBUG_SCRIPTS = false;$' \
	    -o match:'^ *PLUGINS_CONF_DIR = ".*/etc/pkg/";$' \
	    -o match:'^ *PERMISSIVE = false;$' \
	    -o match:'^ *REPO_AUTOUPDATE = true;$' \
	    -o match:'^ *NAMESERVER = "";$' \
	    -o match:'^ *EVENT_PIPE = "";$' \
	    -o match:'^ *FETCH_TIMEOUT = 30;$' \
	    -o match:'^ *UNSET_TIMESTAMP = false;$' \
	    -o match:'^ *SSH_RESTRICT_DIR = "";$' \
	    -e empty              \
	    -s exit:0             \
	    env -i UBSAN_OPTIONS="${UBSAN_OPTIONS}" LSAN_OPTIONS="${LSAN_OPTIONS}" ASAN_OPTIONS="${ASAN_OPTIONS}" PATH="${PATH}" DYLD_LIBRARY_PATH="${DYLD_LIBRARY_PATH}" LD_LIBRARY_PATH="${LD_LIBRARY_PATH}" pkg -C "" -R "" -vv
}

pkg_create_manifest_bad_syntax_body()
{
	mkdir -p testpkg/.metadir
	cat <<EOF >> testpkg/.metadir/+MANIFEST
name: test
version: 1
origin: test
prefix: /usr/local
categories: [test]
comment: this is a test
maintainer: test
www: http://test
desc: <<EOD
A description
EOD
files:
  /usr/local/include/someFile.hp: 'sha256sum' p
EOF
	atf_check \
	    -o empty \
	    -e inline:"${PROGNAME}: Bad format in manifest for key: files\n${PROGNAME}: Error parsing testpkg/.metadir/+MANIFEST\n" \
	    -s exit:1 \
	    pkg create -q -m testpkg/.metadir -r testpkg
}

pkg_repo_load_order_body()
{
	echo "03_repo: { url: file:///03_repo }" > plop.conf
	echo "02_repo: { url: file:///02_repo }" > 02.conf
	echo "01_repo: { url: file:///01_repo }" > 01.conf

	out=$(pkg -o REPOS_DIR=. -vv)
	atf_check \
	    -o match:'.*01_repo\:.*02_repo\:.*03_repo\:.*' \
	    -e empty \
	    -s exit:0 \
	    echo $out
}

double_entry_body()
{
	cat >> pkg.conf <<EOF
pkg_env {}
PKG_ENV : {
 http_proxy: "http://10.0.0.1:3128"
 https_proxy: "http://10.0.0.1:3128"
 ftp_proxy: "http://10.0.0.1:3128"
}
EOF
	atf_check -o ignore pkg -C ./pkg.conf -vv
}

bootstrap_body()
{
	atf_check -o ignore pkg bootstrap
	atf_check -o ignore pkg bootstrap -y
}
