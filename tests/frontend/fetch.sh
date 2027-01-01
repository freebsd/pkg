#! /usr/bin/env atf-sh

. $(atf_get_srcdir)/test_environment.sh

TEST_ROOT=${TMPDIR}
CONF=${TEST_ROOT}/conf
REPOS=${TEST_ROOT}/repos
REPO=${TEST_ROOT}/repo
DB=${TEST_ROOT}/db
CACHE=${TEST_ROOT}/cache
WORK=${TEST_ROOT}/work

PKG_DBDIR=${DB}

tests_init \
	fetch_dep_success \
	fetch_missing \
	fetch_missing_dep \
	fetch_missing_file \
	fetch_missing_dep_file \
	fetch_disabled_repo \
	fetch_file_repo_symlink \
	fetch_mirror_resume \
	fetch_mirror_symlink \
	fetch_mirror_verify \
	fetch_deps_shlibs \
	fetch_deps_provides \
	fetch_file_repo_cached \
	fetch_file_repo_in_cachedir \
	fetch_only_file_repo_cached \
	install_file_repo_in_place \
	install_file_repo_from_cache

test_setup()
{
	variant=$1
	atf_check rm -rf ${TEST_ROOT}/*
	atf_check mkdir -p ${CONF} ${REPOS} ${REPO} ${DB} ${CACHE} ${WORK}
	# Do a local config to avoid permissions-on-system-db errors.
        if ! cat > ${CONF}/pkg.conf << EOF
PKG_CACHEDIR=${CACHE}
PKG_DBDIR=${DB}
REPOS_DIR=[
	${REPOS}
]
repositories: {
        test: { url : file://${REPO} }
}
EOF
	then
	    atf_fail
	fi
	# Create two packages so we at least have a repo.
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg ${WORK}/test test 1 /usr/local
	if ! cat << EOF >> ${WORK}/test.ucl
deps: {
	b: {
		origin: "b",
		version: "1"
	}
}
EOF
	then
	    atf_fail
	fi
	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" create -o ${REPO} -M ${WORK}/test.ucl
	atf_check rm -f ${WORK}/*

	if [ "${variant}" != "missing-pkg" ]; then
		atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg ${WORK}/b b 1 /usr/local
		atf_check \
			-o ignore \
			-e empty \
			-s exit:0 \
			pkg -C "${CONF}/pkg.conf" create -o ${REPO} -M ${WORK}/b.ucl
		atf_check rm -f ${WORK}/*
	fi

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" repo ${REPO}

	if [ "${variant}" = "missing-file" ]; then
		atf_check rm -f ${REPO}/test-1.pkg
	fi
	if [ "${variant}" = "missing-dep-file" ]; then
		atf_check rm -f ${REPO}/b-1.pkg
	fi

	cat << EOF > ${REPOS}/test.conf
test: {
	url: file:///${REPO},
	enabled: true
}
EOF
	atf_check \
		-o ignore \
		pkg -C "${CONF}/pkg.conf" update
	pkg -C "${CONF}/pkg.conf" search .
}

fetch_dep_success_body()
{
	test_setup

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" fetch -U -r test -y -d test
}

fetch_missing_body()
{
	test_setup

	atf_check \
		-o ignore \
		-e not-empty \
		-s not-exit:0 \
		pkg -C "${CONF}/pkg.conf" fetch -r test -y missing
}

fetch_missing_dep_body()
{
	test_setup missing-pkg

	atf_check \
		-o ignore \
		-e match:"pkg: test has a missing dependency: b$" \
		-s not-exit:0 \
		pkg -C "${CONF}/pkg.conf" fetch -r test -d -y test
}

fetch_missing_file_body()
{
	test_setup missing-file

	atf_check \
		-o ignore \
		-e match:"cached package test-1: file://.*/test-1.pkg is missing from repo" \
		-s not-exit:0 \
		pkg -C "${CONF}/pkg.conf" fetch -r test -d -y test
}

fetch_missing_dep_file_body()
{
	test_setup missing-dep-file

	atf_check \
		-o ignore \
		-e match:"cached package b-1: file://.*/b-1.pkg is missing from repo" \
		-s not-exit:0 \
		pkg -C "${CONF}/pkg.conf" fetch -r test -d -y test
}

# Verify that "pkg fetch -r <repo>" works on a disabled repository.
fetch_disabled_repo_body()
{
	atf_check rm -rf ${TEST_ROOT}/*
	atf_check mkdir -p ${CONF} ${REPOS} ${REPO} ${DB} ${CACHE} ${WORK}

	cat > ${CONF}/pkg.conf << EOF
PKG_CACHEDIR=${CACHE}
PKG_DBDIR=${DB}
REPOS_DIR=[
	${REPOS}
]
EOF

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg ${WORK}/test test 1 /usr/local
	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" create -o ${REPO} -M ${WORK}/test.ucl

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" repo ${REPO}

	cat << EOF > ${REPOS}/disabled.conf
disabled_repo: {
	url: file:///${REPO},
	enabled: no
}
EOF

	atf_check \
		-o match:"Updating disabled_repo" \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" update -r disabled_repo

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" fetch -U -r disabled_repo -y test
}

# A package whose file in the repository is a symlink, as into a pool, is
# recorded and verified as the package it points to, in place as in a copy
fetch_file_repo_symlink_body()
{
	test_setup
	atf_check mkdir ${TEST_ROOT}/pool ${TEST_ROOT}/mirror
	atf_check mv ${REPO}/test-1.pkg ${TEST_ROOT}/pool
	atf_check ln -s ../pool/test-1.pkg ${REPO}/test-1.pkg
	atf_check -o ignore -e empty pkg -C "${CONF}/pkg.conf" repo ${REPO}
	atf_check -o ignore pkg -C "${CONF}/pkg.conf" update -f
	atf_check -o ignore -e empty \
		pkg -C "${CONF}/pkg.conf" fetch -U -y test
	atf_check -o ignore -e empty \
		pkg -C "${CONF}/pkg.conf" fetch -U -y -o ${TEST_ROOT}/mirror test
	atf_check cmp ${TEST_ROOT}/mirror/test-1.pkg ${TEST_ROOT}/pool/test-1.pkg
}

# A transfer resumes where it stopped, rather than appending the package
# from its beginning and failing its checksum
fetch_mirror_resume_body()
{
	local f=${TEST_ROOT}/mirror/test-1.pkg

	test_setup
	atf_check mkdir ${TEST_ROOT}/mirror
	head -c 100 ${REPO}/test-1.pkg > ${f}
	atf_check -o ignore -e empty \
		pkg -C "${CONF}/pkg.conf" fetch -y -o ${TEST_ROOT}/mirror test
	atf_check cmp ${f} ${REPO}/test-1.pkg
}

# Mirroring a repository whose packages are stored in Hashed/: the links
# created next to it must point to the packages
fetch_mirror_symlink_body()
{
	atf_check mkdir -p ${CONF} ${REPO} ${DB} ${CACHE} ${WORK}
	cat > ${CONF}/pkg.conf << EOF
PKG_CACHEDIR=${CACHE}
PKG_DBDIR=${DB}
REPOS_DIR=[]
repositories: {
	test: { url : file://${REPO} }
}
EOF
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg ${WORK}/test test 1 /usr/local
	atf_check pkg create -M ${WORK}/test.ucl -o ${REPO}
	atf_check -o ignore pkg repo --hash ${REPO}
	atf_check -o ignore pkg -C "${CONF}/pkg.conf" update

	atf_check -o ignore -e ignore \
		pkg -C "${CONF}/pkg.conf" fetch -y -o ${TEST_ROOT}/mirror -s test
	atf_check test -L ${TEST_ROOT}/mirror/test-1.pkg
	atf_check -o match:"^Hashed/test-1~" \
		readlink ${TEST_ROOT}/mirror/test-1.pkg
	atf_check cmp ${TEST_ROOT}/mirror/test-1.pkg ${REPO}/Hashed/test-1~*.pkg

	# Only a directory named Hashed is one: a destination whose name
	# merely starts with it is not, nothing is linked from above it
	echo keep > ${TEST_ROOT}/test-1.pkg
	atf_check -o ignore -e ignore \
		pkg -C "${CONF}/pkg.conf" fetch -y -o ${TEST_ROOT}/Hashed-mirror -s test
	atf_check -o match:"^Hashed/test-1~" \
		readlink ${TEST_ROOT}/Hashed-mirror/test-1.pkg
	atf_check -o inline:"keep\n" cat ${TEST_ROOT}/test-1.pkg
}

# Packages already fetched are verified even when nothing is left to
# download: one of the right size but altered is fetched again
fetch_mirror_verify_body()
{
	local f=${TEST_ROOT}/mirror/test-1.pkg

	test_setup
	atf_check mkdir ${TEST_ROOT}/mirror
	head -c $(($(wc -c < ${REPO}/test-1.pkg))) /dev/zero > ${f}
	atf_check -o ignore -e match:"checksum mismatch" \
		pkg -C "${CONF}/pkg.conf" fetch -y -o ${TEST_ROOT}/mirror test
	atf_check cmp ${f} ${REPO}/test-1.pkg
}

# Dependencies are not only the declared ones: a package pulled in because
# it provides a required shared library must be fetched as well.
fetch_deps_shlibs_body()
{
	atf_check rm -rf ${TEST_ROOT}/*
	atf_check mkdir -p ${CONF} ${REPOS} ${REPO} ${DB} ${CACHE} ${WORK} ${TEST_ROOT}/dest
	cat > ${CONF}/pkg.conf << EOF
PKG_CACHEDIR=${CACHE}
PKG_DBDIR=${DB}
REPOS_DIR=[
	${REPOS}
]
repositories: {
	test: { url : file://${REPO} }
}
EOF
	atf_check cp $(atf_get_srcdir)/libfoo.so.1 ${WORK}/libfoo.so.1
	atf_check cp $(atf_get_srcdir)/libtest2fbsd.so.1 ${WORK}/libtest2fbsd.so.1

	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg ${WORK}/zzz zzz 1.0 /
	cat << EOF >> ${WORK}/zzz.ucl
files: {
	${WORK}/libfoo.so.1: "",
}
EOF
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg ${WORK}/aaa aaa 1.0 /
	cat << EOF >> ${WORK}/aaa.ucl
files: {
	${WORK}/libtest2fbsd.so.1: "",
}
EOF
	# The test data are FreeBSD shared libraries: tell pkg to analyse
	# them for the FreeBSD ABI, otherwise the files are ignored when
	# pkg targets another OS.
	atf_check -o ignore -e empty -s exit:0 \
	    pkg -C "${CONF}/pkg.conf" \
	    -o IGNORE_OSMAJOR=1 -o ABI_FILE=$(atf_get_srcdir)/libfoo.so.1 \
	    create -o ${REPO} -M ${WORK}/zzz.ucl
	atf_check -o ignore -e empty -s exit:0 \
	    pkg -C "${CONF}/pkg.conf" \
	    -o IGNORE_OSMAJOR=1 -o ABI_FILE=$(atf_get_srcdir)/libfoo.so.1 \
	    create -o ${REPO} -M ${WORK}/aaa.ucl
	atf_check -o ignore pkg -C "${CONF}/pkg.conf" repo ${REPO}
	atf_check -o ignore pkg -C "${CONF}/pkg.conf" update

	atf_check -o ignore -e empty -s exit:0 \
	    pkg -C "${CONF}/pkg.conf" \
	    fetch -U -r test -d -y -o ${TEST_ROOT}/dest aaa
	atf_check test -f ${TEST_ROOT}/dest/aaa-1.0.pkg
	atf_check test -f ${TEST_ROOT}/dest/zzz-1.0.pkg
}

# Same as fetch_deps_shlibs but with named provides and requires.
fetch_deps_provides_body()
{
	atf_check rm -rf ${TEST_ROOT}/*
	atf_check mkdir -p ${CONF} ${REPOS} ${REPO} ${DB} ${CACHE} ${WORK} ${TEST_ROOT}/dest
	cat > ${CONF}/pkg.conf << EOF
PKG_CACHEDIR=${CACHE}
PKG_DBDIR=${DB}
REPOS_DIR=[
	${REPOS}
]
repositories: {
	test: { url : file://${REPO} }
}
EOF
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg ${WORK}/zzz zzz 1.0 /usr/local
	cat << EOF >> ${WORK}/zzz.ucl
provides: [libfoo-1]
EOF
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg ${WORK}/aaa aaa 1.0 /usr/local
	cat << EOF >> ${WORK}/aaa.ucl
requires: [libfoo-1]
EOF
	atf_check -o ignore -e empty -s exit:0 \
	    pkg -C "${CONF}/pkg.conf" create -o ${REPO} -M ${WORK}/zzz.ucl
	atf_check -o ignore -e empty -s exit:0 \
	    pkg -C "${CONF}/pkg.conf" create -o ${REPO} -M ${WORK}/aaa.ucl
	atf_check -o ignore pkg -C "${CONF}/pkg.conf" repo ${REPO}
	atf_check -o ignore pkg -C "${CONF}/pkg.conf" update

	atf_check -o ignore -e empty -s exit:0 \
	    pkg -C "${CONF}/pkg.conf" \
	    fetch -U -r test -d -y -o ${TEST_ROOT}/dest aaa
	atf_check test -f ${TEST_ROOT}/dest/aaa-1.0.pkg
	atf_check test -f ${TEST_ROOT}/dest/zzz-1.0.pkg
}


# pkg fetch copies the packages of a file:// repository into the cache
fetch_file_repo_cached_body()
{
	test_setup

	atf_check \
		-o save:${TEST_ROOT}/repo.before \
		sh -c "cd ${REPO} && find . | LC_ALL=C sort"
	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" fetch -U -r test -y -d test
	atf_check -s exit:0 test -f ${CACHE}/test-1.pkg
	atf_check -s exit:0 test -f ${CACHE}/b-1.pkg
	atf_check \
		-o file:${TEST_ROOT}/repo.before \
		sh -c "cd ${REPO} && find . | LC_ALL=C sort"
}

# unless they are in the cache directory already
fetch_file_repo_in_cachedir_body()
{
	test_setup

	atf_check \
		-o save:${TEST_ROOT}/repo.before \
		sh -c "cd ${REPO} && find . | LC_ALL=C sort"
	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		env PKG_CACHEDIR=${REPO} pkg -C "${CONF}/pkg.conf" fetch -U -r test -y -d test
	atf_check -o empty ls ${CACHE}
	atf_check \
		-o file:${TEST_ROOT}/repo.before \
		sh -c "cd ${REPO} && find . | LC_ALL=C sort"
}

# pkg install -F and pkg upgrade -F copy them, too
fetch_only_file_repo_cached_body()
{
	test_setup

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" install -F -U -r test -y test
	atf_check -s exit:0 test -f ${CACHE}/test-1.pkg
	atf_check -s exit:0 test -f ${CACHE}/b-1.pkg
	atf_check \
		-o empty \
		pkg -C "${CONF}/pkg.conf" query -a %n
}

# a regular install keeps using them in place
install_file_repo_in_place_body()
{
	test_setup

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" install -U -r test -y test
	atf_check -o empty ls ${CACHE}
	atf_check \
		-o inline:"b\ntest\n" \
		pkg -C "${CONF}/pkg.conf" query -a %n
}

# if the file:// repository disappears after fetching, installing falls back to
# the cached copies
install_file_repo_from_cache_body()
{
	test_setup

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" install -F -U -r test -y test
	atf_check rm -rf ${REPO}
	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C "${CONF}/pkg.conf" install -U -r test -y test
	atf_check \
		-o inline:"b\ntest\n" \
		pkg -C "${CONF}/pkg.conf" query -a %n
}
