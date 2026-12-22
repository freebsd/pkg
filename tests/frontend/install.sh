#! /usr/bin/env atf-sh

. $(atf_get_srcdir)/test_environment.sh

tests_init \
	metalog \
	metalog_directories \
	reinstall \
	pre_script_fail \
	pre_transaction_fail \
	pre_transaction_lua_fail \
	pre_transaction_upgrade \
	post_script_ignored \
	install_missing_dep \
	install_register_only \
	install_register_only_empty \
	install_autoremove \
	install_autoremove_flag \
	install_suggest_clear_automatic \
	install_suggest_set_automatic \
	install_no_suggest_when_flag_matches \
	install_from_url \
	install_automatic_flag_not_on_upgrade \
	install_disabled_repo \
	install_vulnerable \
	install_vulnerable_not_in_range \
	install_vulnerable_no_vuln_db \
	install_local_file_upgrade \
	install_ignore_unavailable

test_setup()
{
	# Do a local config to avoid permissions-on-system-db errors.
        cat > ${TMPDIR}/pkg.conf << EOF
PKG_CACHEDIR=${TMPDIR}/cache
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[
	${TMPDIR}/reposconf
]
repositories: {
        local: { url : file://${TMPDIR} }
}
EOF
	mkdir -p ${TMPDIR}/reposconf
	cat << EOF > ${TMPDIR}/reposconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF
}

metalog_body()
{
        atf_skip_on Linux Test fails on Linux

	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1 /
	atf_check touch ${TMPDIR}/testfile1
	echo "@(root,wheel,640,) testfile1" > test.plist
	echo "test123" > ${TMPDIR}/testfile2
	echo "@(daemon,nobody,644,) testfile2" >> test.plist
	atf_check ln -s ${TMPDIR}/testfile1 ${TMPDIR}/testlink1
	echo "@ testlink1" >> test.plist
	ln ${TMPDIR}/testfile2 ${TMPDIR}/testhlink2
	echo "@ testhlink2" >> test.plist
	atf_check mkdir -p ${TMPDIR}/testdir1/foo/bar/baz
	atf_check mkdir -p ${TMPDIR}/testdir1/foo/bar/baz2
	echo "@dir testdir1/foo/bar/baz" >> test.plist
	echo "@dir testdir1/foo/bar/baz2" >> test.plist
	atf_check mkdir ${TMPDIR}/testdir2
	atf_check chmod 750 ${TMPDIR}/testdir2
	echo "@dir(daemon) testdir2" >> test.plist

	atf_check \
		-o ignore \
		pkg create -r ${TMPDIR} -M test.ucl -p test.plist

	atf_check \
		-o ignore \
		pkg repo .

	mkdir reposconf
	cat << EOF > reposconf/repo.conf
local: {
	url: file:///${TMPDIR},
	enabled: true
}
EOF

	atf_check \
		-o ignore \
		mkdir ${TMPDIR}/root

	atf_check \
		-o ignore \
		pkg -o REPOS_DIR="${TMPDIR}/reposconf" -o METALOG=${TMPDIR}/METALOG -r ${TMPDIR}/root install -y test

	atf_check \
		-o match:"./testfile1 type=file uname=root gname=wheel mode=640" \
		-o match:"./testfile2 type=file uname=daemon gname=nobody mode=644" \
		-o match:"./testlink1 type=link uname=root gname=wheel mode=755 link=${TMPDIR}/testfile1" \
		-o match:"./testhlink2 type=file uname=root gname=wheel mode=644" \
		-o match:"./testdir1 type=dir uname=root gname=wheel mode=755" \
		-o match:"./testdir1/foo type=dir uname=root gname=wheel mode=755" \
		-o match:"./testdir1/foo/bar type=dir uname=root gname=wheel mode=755" \
		-o match:"./testdir1/foo/bar/baz type=dir uname=root gname=wheel mode=755" \
		-o match:"./testdir2 type=dir uname=daemon gname=wheel mode=750" \
		cat ${TMPDIR}/METALOG
}

# The directories needed to hold the files of a package but not declared by
# it must be logged in the metalog, from the parents to the children, even
# when the directory already holds a file.
metalog_directories_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1 /
	atf_check mkdir -p ${TMPDIR}/rootdir/foo/bar/baz
	atf_check touch ${TMPDIR}/rootdir/foo/bar.sh
	atf_check touch ${TMPDIR}/rootdir/foo/bar/baz.sh
	atf_check touch ${TMPDIR}/rootdir/foo/bar/baz/qux.sh
	cat > test.plist << EOF
@(root,wheel,0755,) /foo/bar.sh
@(root,wheel,0755,) /foo/bar/baz.sh
@(root,wheel,0755,) /foo/bar/baz/qux.sh
EOF

	atf_check \
		-o ignore \
		pkg create -r ${TMPDIR}/rootdir -M test.ucl -p test.plist

	atf_check \
		-o ignore \
		mkdir ${TMPDIR}/target

	atf_check \
		-o ignore \
		-e ignore \
		pkg -o METALOG=${TMPDIR}/METALOG -r ${TMPDIR}/target add ${TMPDIR}/test-1.pkg

	atf_check -o inline:"\
./foo type=dir uname=root gname=wheel mode=755
./foo/bar type=dir uname=root gname=wheel mode=755
./foo/bar/baz type=dir uname=root gname=wheel mode=755
./foo/bar.sh type=file uname=root gname=wheel mode=755
./foo/bar/baz.sh type=file uname=root gname=wheel mode=755
./foo/bar/baz/qux.sh type=file uname=root gname=wheel mode=755
" cat ${TMPDIR}/METALOG
}

reinstall_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1 /usr/local

	atf_check \
		-o ignore \
		pkg register -M test.ucl

	atf_check \
		-o ignore \
		pkg create -M test.ucl

	atf_check \
		-o ignore \
		pkg repo .

	mkdir reposconf
	cat << EOF > reposconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF

	atf_check \
		-o ignore \
		pkg -o REPOS_DIR="${TMPDIR}/reposconf" install -y test
}

pre_script_fail_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1
	cat << EOF >> test.ucl
scripts: {
   pre-install: "exit 1"
}
EOF

	atf_check \
		-o ignore \
		pkg create -M test.ucl

	atf_check -o ignore \
		-e inline:"${PROGNAME}: PRE-INSTALL script failed\n" \
		-s exit:3 \
		pkg -o REPOS_DIR="/dev/null" install -y ${TMPDIR}/test-1.pkg
}

post_script_ignored_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1
	cat << EOF >> test.ucl
scripts: {
   post-install: "exit 1"
}
EOF

	atf_check \
		-o ignore \
		pkg create -M test.ucl

	atf_check -o ignore \
		-e inline:"${PROGNAME}: POST-INSTALL script failed\n" \
		pkg -o REPOS_DIR="/dev/null" install -y ${TMPDIR}/test-1.pkg
}

install_missing_dep_body()
{
	test_setup

	# Create one package so we at least have a repo.
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg ${TMPDIR}/test test 1 /usr/local
	cat << EOF >> ${TMPDIR}/test.ucl
deps: {
	b: {
		origin: "wedontcare",
		version: "1"
	}
}
EOF
	atf_check \
		-o ignore \
		pkg -C "${TMPDIR}/pkg.conf" create -o ${TMPDIR} -M ${TMPDIR}/test.ucl

	atf_check \
		-o ignore \
		pkg  -C "${TMPDIR}/pkg.conf" repo ${TMPDIR}

	mkdir -p ${TMPDIR}/reposconf
	cat << EOF > ${TMPDIR}/reposconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF

	atf_check \
		-o ignore \
		-e not-empty \
		-s not-exit:0 \
		pkg -C "${TMPDIR}/pkg.conf" install -y test
}

install_register_only_body()
{
	test_setup

	touch file1
	mkdir dir
	touch dir/file2

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1" "${TMPDIR}"
	cat << EOF >> test.ucl
files: {
    ${TMPDIR}/file1: "",
    ${TMPDIR}/dir/file2: "",
}
EOF

	mkdir repoconf
	cat << EOF > repoconf/repo.conf
repo: {
	url: file:///$TMPDIR/repo,
	enabled: true
}
EOF

	mkdir repo

	atf_check \
		-o empty \
		-e empty \
		-s exit:0 \
		pkg create -M test.ucl -o repo

	rm file1
	rm dir/file2
	rmdir dir

	ls
	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg repo repo

	export REPOS_DIR="${TMPDIR}/repoconf"
	atf_check \
		-o ignore \
		-s exit:0 \
		pkg install -r repo -y --register-only test

	atf_check \
		-o inline:"0\n" \
		-e empty \
		pkg query "%a" test

	atf_check \
		-o ignore \
		-e ignore \
		-s exit:1 \
		test -f file1

	atf_check \
		-o ignore \
		-e ignore \
		-s exit:1 \
		test -d dir
}

install_register_only_empty_body()
{
	test_setup

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1" "${TMPDIR}"

	mkdir repoconf
	cat << EOF > repoconf/repo.conf
repo: {
	url: file:///$TMPDIR/repo,
	enabled: true
}
EOF

	mkdir repo

	atf_check \
		-o empty \
		-e empty \
		-s exit:0 \
		pkg create -M test.ucl -o repo

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg repo repo

	export REPOS_DIR="${TMPDIR}/repoconf"
	atf_check \
		-o ignore \
		-s exit:0 \
		pkg install -r repo -y --register-only test

	atf_check \
		-o inline:"0\n" \
		-e empty \
		pkg query "%a" test
}

install_autoremove_body() {
	# Pre-register: olddep (automatic), master depends on olddep
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "olddep" "olddep" "1"
	atf_check -o ignore pkg register -A -M olddep.ucl

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "master" "master" "1"
	cat << EOF >> master.ucl
deps: {
	olddep {
		origin: olddep,
		version: 1
	}
}
EOF
	atf_check -o ignore pkg register -M master.ucl

	# Create master v2 in repo (no longer depends on olddep)
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "master2" "master" "2"
	atf_check pkg create -M master2.ucl -o ./repo

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
AUTOREMOVE=YES
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore pkg -C ./pkg.conf update -f

	# Install/upgrade master: olddep should be autoremoved
	atf_check \
		-o match:"Upgrading master" \
		-o match:"Deinstalling olddep" \
		-s exit:0 \
		pkg -C ./pkg.conf install -y master

	atf_check -s exit:0 pkg info -e master
	atf_check -s exit:1 pkg info -e olddep
}

install_autoremove_flag_body() {
	# Same scenario but with --autoremove flag
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "olddep" "olddep" "1"
	atf_check -o ignore pkg register -A -M olddep.ucl

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "master" "master" "1"
	cat << EOF >> master.ucl
deps: {
	olddep {
		origin: olddep,
		version: 1
	}
}
EOF
	atf_check -o ignore pkg register -M master.ucl

	# Create master v2 in repo (no longer depends on olddep)
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "master2" "master" "2"
	atf_check pkg create -M master2.ucl -o ./repo

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore pkg -C ./pkg.conf update -f

	# Install/upgrade master with --autoremove: olddep should be removed
	atf_check \
		-o match:"Upgrading master" \
		-o match:"Deinstalling olddep" \
		-s exit:0 \
		pkg -C ./pkg.conf install -y --autoremove master

	atf_check -s exit:0 pkg info -e master
	atf_check -s exit:1 pkg info -e olddep
}

install_suggest_clear_automatic_body() {
	# pkg install foo when foo is already installed with automatic=1
	# should suggest clearing the automatic flag
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"

	# Register as automatic
	atf_check -o ignore pkg register -A -M test.ucl

	atf_check \
		-o inline:"1\n" \
		pkg query "%a" test

	# Create repo with same package
	atf_check pkg create -M test.ucl -o ./repo

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore pkg -C ./pkg.conf update -f

	atf_check -o ignore pkg -C ./pkg.conf install -Uny test
	atf_check -o inline:"1\n" pkg query "%a" test

	atf_check -o ignore pkg -C ./pkg.conf install -UFy test
	atf_check -o inline:"1\n" pkg query "%a" test

	# pkg install -y test: should toggle automatic from 1 to 0
	atf_check \
		-o not-match:"already installed" \
		-s exit:0 \
		pkg -C ./pkg.conf install -y test

	# Verify automatic flag was cleared
	atf_check \
		-o inline:"0\n" \
		pkg query "%a" test
}

install_suggest_set_automatic_body() {
	# pkg install -A foo when foo is already installed with automatic=0
	# should suggest setting the automatic flag
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"

	# Register as non-automatic
	atf_check -o ignore pkg register -M test.ucl

	atf_check \
		-o inline:"0\n" \
		pkg query "%a" test

	# Create repo with same package
	atf_check pkg create -M test.ucl -o ./repo

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore pkg -C ./pkg.conf update -f

	atf_check -o ignore pkg -C ./pkg.conf install -UAny test
	atf_check -o inline:"0\n" pkg query "%a" test

	atf_check -o ignore pkg -C ./pkg.conf install -UAFy test
	atf_check -o inline:"0\n" pkg query "%a" test

	# pkg install -Ay test: should toggle automatic from 0 to 1
	atf_check \
		-o not-match:"already installed" \
		-s exit:0 \
		pkg -C ./pkg.conf install -Ay test

	# Verify automatic flag was set
	atf_check \
		-o inline:"1\n" \
		pkg query "%a" test
}

install_no_suggest_when_flag_matches_body() {
	# pkg install foo when foo is already installed with automatic=0
	# should not suggest anything, just print the standard message
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"

	# Register as non-automatic
	atf_check -o ignore pkg register -M test.ucl

	atf_check \
		-o inline:"0\n" \
		pkg query "%a" test

	# Create repo with same package
	atf_check pkg create -M test.ucl -o ./repo

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore pkg -C ./pkg.conf update -f

	# pkg install -y test: flag already matches, standard message
	atf_check \
		-o match:"already installed" \
		-o not-match:"Mark as" \
		-s exit:0 \
		pkg -C ./pkg.conf install -y test

	# Flag should remain 0
	atf_check \
		-o inline:"0\n" \
		pkg query "%a" test
}

install_automatic_flag_not_on_upgrade_body() {
	# Issue #1350: pkg install -Ay newpkg base should NOT mark base
	# as automatic when base is being upgraded (not newly installed).
	# Only genuinely new installs should get -A.

	# Install base v1 as non-automatic
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "base" "base" "1"
	atf_check -o ignore pkg register -M base.ucl

	atf_check \
		-o inline:"0\n" \
		pkg query "%a" base

	# Create repo with base v2 and newpkg v1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "base2" "base" "2"
	atf_check pkg create -M base2.ucl -o ./repo

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "newpkg" "newpkg" "1"
	atf_check pkg create -M newpkg.ucl -o ./repo

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore pkg -C ./pkg.conf update -f

	atf_check -o match:"UPGRADED" -o not-match:"already installed" \
		pkg -C ./pkg.conf install -UnAy newpkg base
	atf_check -o inline:"1 0\n" pkg query "%v %a" base
	atf_check -s exit:1 pkg info -e newpkg

	# Install both with -Ay: base is upgraded, newpkg is new
	atf_check \
		-o match:"Installing newpkg" \
		-o match:"Upgrading base" \
		-e ignore \
		-s exit:0 \
		pkg -C ./pkg.conf install -Ay newpkg base

	# newpkg should be automatic (newly installed with -A)
	atf_check \
		-o inline:"1\n" \
		pkg query "%a" newpkg

	# base should still be non-automatic (only upgraded, not newly installed)
	atf_check \
		-o inline:"0\n" \
		pkg query "%a" base
}

install_from_url_body() {
	# pkg install should accept file:// URLs
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"

	atf_check pkg create -M test.ucl -o ./repo

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore pkg -C ./pkg.conf update -f

	# Install from a file:// URL
	atf_check \
		-o match:"Installing test" \
		-s exit:0 \
		pkg -C ./pkg.conf install -y file://${TMPDIR}/repo/test-1.pkg

	atf_check -s exit:0 pkg info -e test
}

# Verify that "pkg install -r <repo>" works on a disabled repository.
install_disabled_repo_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1" "${TMPDIR}"
	atf_check pkg create -M test.ucl
	atf_check -o ignore pkg repo .

	mkdir repos
	cat <<EOF > repos/myrepo.conf
myrepo: {
	url: "file://${TMPDIR}",
	enabled: no
}
EOF

	atf_check \
		-o match:"Updating myrepo" \
		-s exit:0 \
		pkg -R repos update -r myrepo

	atf_check \
		-o match:"Installing test" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repos" -o PKG_CACHEDIR="${TMPDIR}" \
		install -y -r myrepo test

	atf_check -s exit:0 pkg info -e test
}

install_vulnerable_body()
{
	# Create a package and repo
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "vuln" "vuln" "1.5"
	atf_check pkg create -M vuln.ucl
	atf_check -o ignore pkg repo .

	mkdir repoconf
	cat <<EOF > repoconf/repo.conf
local: {
	url: "file://${TMPDIR}",
	enabled: true
}
EOF

	# Create freebsd-osv.json in PKG_DBDIR (current dir)
	cat > freebsd-osv.json << 'VULN'
[
    {
    "affected": [
        {
        "package": {
            "ecosystem": "FreeBSD:ports",
            "name": "vuln"
        },
        "ranges": [
            {
            "events": [
                {
                "introduced": "1.0"
                },
                {
                "fixed": "2.0"
                }
            ],
            "type": "ECOSYSTEM"
            }
        ]
        }
    ],
    "database_specific": {
        "discovery": "2024-01-01T00:00:00Z",
        "references": {
        "cvename": [
            "CVE-2024-00001"
        ]
        },
        "vid": "test-vuln-001"
    },
    "details": "Example description\n",
    "id": "FreeBSD-2024-0001",
    "modified": "2024-01-01T00:00:00Z",
    "published": "2024-01-01T00:00:00Z",
    "references": [
        {
        "type": "ADVISORY",
        "url": "https://cveawg.mitre.org/api/cve/CVE-2024-00001"
        }
    ],
    "schema_version": "1.7.0",
    "summary": "Test vulnerability in test package"
    }
]
VULN

	atf_check \
		-o ignore \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" -o PKG_CACHEDIR="${TMPDIR}" \
		update

	# Install with dry-run: should show vulnerability markers
	atf_check \
		-o match:"\(vulnerable!\)" \
		-o match:"WARNING: 1 package.* have known vulnerabilities" \
		-s exit:1 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" -o PKG_CACHEDIR="${TMPDIR}" \
		install -n vuln
}

install_vulnerable_not_in_range_body()
{
	# Create a package outside the vulnerable range
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "safe" "safe" "3.0"
	atf_check pkg create -M safe.ucl
	atf_check -o ignore pkg repo .

	mkdir repoconf
	cat <<EOF > repoconf/repo.conf
local: {
	url: "file://${TMPDIR}",
	enabled: true
}
EOF

	# Vulnerability only affects versions < 2.0
	cat > freebsd-osv.json << 'VULN'
[
    {
    "affected": [
        {
        "package": {
            "ecosystem": "FreeBSD:ports",
            "name": "safe"
        },
        "ranges": [
            {
            "events": [
                {
                "introduced": "1.0"
                },
                {
                "fixed": "2.0"
                }
            ],
            "type": "ECOSYSTEM"
            }
        ]
        }
    ],
    "database_specific": {
        "discovery": "2024-01-01T00:00:00Z",
        "references": {
        "cvename": [
            "CVE-2024-00001"
        ]
        },
        "vid": "test-vuln-001"
    },
    "details": "Example description\n",
    "id": "FreeBSD-2024-0001",
    "modified": "2024-01-01T00:00:00Z",
    "published": "2024-01-01T00:00:00Z",
    "references": [
        {
        "type": "ADVISORY",
        "url": "https://cveawg.mitre.org/api/cve/CVE-2024-00001"
        }
    ],
    "schema_version": "1.7.0",
    "summary": "Test vulnerability in test package"
    }
]
VULN

	atf_check \
		-o ignore \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" -o PKG_CACHEDIR="${TMPDIR}" \
		update

	# safe-3.0 is NOT in range -> no vulnerability marker
	atf_check \
		-o not-match:"\(vulnerable!\)" \
		-o not-match:"WARNING.*vulnerabilities" \
		-s exit:1 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" -o PKG_CACHEDIR="${TMPDIR}" \
		install -n safe
}

install_vulnerable_no_vuln_db_body()
{
	# Create a package and repo, but no freebsd-osv.json
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1.0"
	atf_check pkg create -M test.ucl
	atf_check -o ignore pkg repo .

	mkdir repoconf
	cat <<EOF > repoconf/repo.conf
local: {
	url: "file://${TMPDIR}",
	enabled: true
}
EOF

	atf_check \
		-o ignore \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" -o PKG_CACHEDIR="${TMPDIR}" \
		update

	# No freebsd-osv.json -> no vulnerability output, install proceeds normally
	atf_check \
		-o not-match:"\(vulnerable!\)" \
		-o not-match:"WARNING.*vulnerabilities" \
		-s exit:1 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" -o PKG_CACHEDIR="${TMPDIR}" \
		install -n test
}

# PR #2261: installing/upgrading a package from a local file when the package
# is already installed must not pass a NULL path to archive_read_open_filename().
install_local_file_upgrade_body()
{
	# Install v1 from a local .pkg file
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"
	atf_check pkg create -M test.ucl

	atf_check \
		-o match:"Installing test" \
		-s exit:0 \
		pkg -o REPOS_DIR="/dev/null" -o PKG_CACHEDIR="${TMPDIR}" \
		install -y ${TMPDIR}/test-1.pkg

	atf_check -s exit:0 pkg info -e test

	# Now upgrade from a local .pkg file (the package is already installed)
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "2"
	atf_check pkg create -M test.ucl

	atf_check \
		-o not-match:"archive_read_open_filename" \
		-o match:"test: 1 -> 2" \
		-o match:"Number of packages to be upgraded: 1" \
		-s exit:0 \
		pkg -o REPOS_DIR="/dev/null" -o PKG_CACHEDIR="${TMPDIR}" \
		install -y ${TMPDIR}/test-2.pkg

	atf_check -s exit:0 pkg info -e test
	atf_check -o match:"2" pkg query "%v" test

	# An explicit older archive must remain usable for rollback.
	atf_check -o match:"Number of packages to be downgraded: 1" \
	    -o match:"test: 2 -> 1" \
	    pkg -o REPOS_DIR=/dev/null -o PKG_CACHEDIR="${TMPDIR}" \
	    install -y "${TMPDIR}/test-1.pkg"
	atf_check -o inline:"1\n" pkg query "%v" test

	atf_check -s exit:1 -o match:"Number of packages to be reinstalled: 1" \
	    pkg -o REPOS_DIR=/dev/null -o PKG_CACHEDIR="${TMPDIR}" \
	    install -Un "${TMPDIR}/test-1.pkg"

	# A local archive must respect the installed package's lock.
	atf_check -o ignore pkg lock -y test
	atf_check -s exit:1 -o match:"test-1 is locked" \
	    pkg -o REPOS_DIR=/dev/null -o PKG_CACHEDIR="${TMPDIR}" \
	    install -y "${TMPDIR}/test-2.pkg"
	atf_check -o inline:"1 1\n" pkg query "%v %k" test
}

# A pre-transaction script runs before the transaction starts: if it fails,
# nothing is installed, whatever the package does later.
pre_transaction_fail_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1
	cat << EOF >> test.ucl
scripts: {
   pre-transaction: "exit 1"
}
EOF
	mkdir repo
	atf_check -o ignore pkg create -o repo -M test.ucl
	atf_check -o ignore pkg repo repo

	cat > pkg.conf << EOF
PKG_DBDIR=${TMPDIR}
PKG_CACHEDIR=${TMPDIR}/cache
REPOS_DIR=[]
repositories: {
	local: { url: "file://${TMPDIR}/repo" }
}
EOF
	atf_check -o ignore pkg -C ./pkg.conf update
	atf_check \
		-e match:"PRE-TRANSACTION script failed" \
		-o ignore \
		-s exit:3 \
		pkg -C ./pkg.conf install -y test
	atf_check -s exit:1 pkg info -e test
}

# Same with a lua pre-transaction script.
pre_transaction_lua_fail_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1
	cat << EOF >> test.ucl
lua_scripts: {
   pre-transaction: [ 'error("no way")' ]
}
EOF
	mkdir repo
	atf_check -o ignore pkg create -o repo -M test.ucl
	atf_check -o ignore pkg repo repo

	cat > pkg.conf << EOF
PKG_DBDIR=${TMPDIR}
PKG_CACHEDIR=${TMPDIR}/cache
REPOS_DIR=[]
repositories: {
	local: { url: "file://${TMPDIR}/repo" }
}
EOF
	atf_check -o ignore pkg -C ./pkg.conf update
	atf_check \
		-e match:"lua script failed" \
		-o ignore \
		-s exit:3 \
		pkg -C ./pkg.conf install -y test
	atf_check -s exit:1 pkg info -e test
}

# The lua script runs before the shell one, and both know whether the package
# is being installed or upgraded.
pre_transaction_upgrade_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1
	cat << EOF >> test.ucl
scripts: {
   pre-transaction: "echo shell-\${PKG_UPGRADE}"
}
lua_scripts: {
   pre-transaction: [ 'print("lua-" .. tostring(pkg_upgrade))' ]
}
EOF
	mkdir repo
	atf_check -o ignore pkg create -o repo -M test.ucl
	atf_check -o ignore pkg repo repo

	cat > pkg.conf << EOF
PKG_DBDIR=${TMPDIR}
PKG_CACHEDIR=${TMPDIR}/cache
REPOS_DIR=[]
repositories: {
	local: { url: "file://${TMPDIR}/repo" }
}
EOF
	atf_check -o ignore pkg -C ./pkg.conf update
	atf_check \
		-o save:${TMPDIR}/out \
		-s exit:0 \
		pkg -C ./pkg.conf install -y test
	atf_check -o inline:"lua-false\nshell-\n" sh -c \
		"grep -E '^(lua|shell)-' ${TMPDIR}/out"

	# A newer version, installed over the old one
	atf_check -o ignore rm ${TMPDIR}/repo/test-1.pkg
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 2
	cat << EOF >> test.ucl
scripts: {
   pre-transaction: "echo shell-\${PKG_UPGRADE}"
}
lua_scripts: {
   pre-transaction: [ 'print("lua-" .. tostring(pkg_upgrade))' ]
}
EOF
	atf_check -o ignore pkg create -o repo -M test.ucl
	sleep 1
	atf_check -o ignore pkg repo repo
	atf_check -o ignore pkg -C ./pkg.conf update -f
	atf_check \
		-o save:${TMPDIR}/out2 \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -y
	atf_check -o inline:"lua-true\nshell-true\n" sh -c \
		"grep -E '^(lua|shell)-' ${TMPDIR}/out2"
}

install_ignore_unavailable_body()
{
	test_setup

	# Create one package so we at least have a repo.
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg ${TMPDIR}/test test 1 /usr/local
	atf_check \
		-o ignore \
		pkg -C "${TMPDIR}/pkg.conf" create -o ${TMPDIR} -M ${TMPDIR}/test.ucl
	atf_check \
		-o ignore \
		pkg -C "${TMPDIR}/pkg.conf" repo ${TMPDIR}

	# A single unavailable package fails the whole request.
	atf_check \
		-o ignore \
		-e ignore \
		-s exit:1 \
		pkg -C "${TMPDIR}/pkg.conf" install -y -n test missing
	atf_check -o ignore -s exit:1 pkg -C "${TMPDIR}/pkg.conf" info -q test

	# The available packages are installed, the other ones are reported and
	# skipped.
	atf_check \
		-o match:"Package 'missing' is not available in the repositories, skipping" \
		-e ignore \
		pkg -C "${TMPDIR}/pkg.conf" install -y --ignore-unavailable test missing
	atf_check -o ignore pkg -C "${TMPDIR}/pkg.conf" info -q test

	# A local package file which exists but cannot be read is still an error.
	atf_check -o ignore touch ${TMPDIR}/broken.pkg
	atf_check \
		-o ignore \
		-e ignore \
		-s exit:1 \
		pkg -C "${TMPDIR}/pkg.conf" install -y --ignore-unavailable ${TMPDIR}/broken.pkg
}
