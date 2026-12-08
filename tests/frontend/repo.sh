#! /usr/bin/env atf-sh

. $(atf_get_srcdir)/test_environment.sh

tests_init \
	repo_v2 \
	repo_multiversion \
	repo_multiformat \
	repo_symlinks \
	repo_content \
	repo_extra_fields \
	repo_filelist_data \
	repo_filelist_nofiles

repo_v2_body() {
	touch plop
	touch bla
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1 "${TMPDIR}"
	cat >> test.ucl << EOF
files: {
	"${TMPDIR}/plop": ""
	"${TMPDIR}/bla": ""
}
EOF

	cat > meta.ucl << EOF
version = 2
EOF
	atf_check \
		-o empty \
		-e empty \
		-s exit:0 \
		pkg create -M test.ucl

	atf_check \
		-o inline:"Creating repository in .:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg repo --meta-file meta.ucl .

	ln -s test-1.pkg test.pkg

	atf_check \
		-o inline:"Creating repository in .:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg repo --meta-file meta.ucl .

	if [ `uname -s` = "Darwin" ]; then
		atf_pass
	fi

	atf_check -s exit:127 -o ignore -e ignore "ls digest.pkg"

	mkdir Latest
	ln -s test-1.pkg Latest/test.pkg

	atf_check \
		-o inline:"Creating repository in .:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg repo .

}

repo_multiversion_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1.0 "${TMPDIR}"
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg test1 test 1.1 "${TMPDIR}"
	for i in test test1; do
		atf_check pkg create -M $i.ucl
	done

	atf_check \
		-o inline:"Creating repository in .:  done\nPacking files for repository:  done\n" \
		pkg repo .

	cat > pkg.conf << EOF
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR} }
}
EOF

	atf_check -o ignore \
		pkg -C ./pkg.conf update

	# Ensure we can pickup the old version
	atf_check -o match:"Installing test-1\.0" \
		pkg -C ./pkg.conf install -y test-1.0

	atf_check -o match:"Upgrading.*to 1\.1" \
		pkg -C ./pkg.conf install -y test

	atf_check -o ignore pkg delete -y test

	atf_check -o match:"Installing test-1\.0" \
		pkg -C ./pkg.conf install -y test-1.0

	atf_check -o match:"Upgrading.*to 1\.1" \
		pkg -C ./pkg.conf upgrade -y

	atf_check -o ignore pkg -C ./pkg.conf delete -y test

	# Ensure the latest version is installed
	atf_check -o match:"Installing test-1.1" \
		pkg -C ./pkg.conf install -y test
}

repo_multiformat_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1.0 "${TMPDIR}"
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg plop plop 1.1 "${TMPDIR}"
	atf_check pkg create -M test.ucl
	atf_check pkg create --format tar -M plop.ucl

	atf_check \
		-o inline:"Creating repository in .:  done\nPacking files for repository:  done\n" \
		pkg repo .

	cat > pkg.conf << EOF
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR} }
}
EOF

	atf_check -o ignore \
		pkg -C ./pkg.conf update

	# Ensure we can pickup the old version
	atf_check -o match:"Installing test-1\.0" \
		pkg -C ./pkg.conf install -y test

	atf_check -o match:"Installing plop-1\.1" \
		pkg -C ./pkg.conf install -y plop
}

repo_symlinks_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1.0 "${TMPDIR}"
	atf_check pkg create --format txz -M test.ucl
	mkdir repo
	ln -sf ../test-1.0.pkg ./repo/meh-1.0.pkg
	atf_check -o ignore pkg repo repo
	cat > pkg.conf << EOF
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o ignore \
		pkg -C ./pkg.conf update
	atf_check -o inline:"test\n" \
		pkg -C ./pkg.conf rquery "%n"
	atf_check -o inline:"test\n" \
		pkg -C ./pkg.conf rquery -a "%n"
	atf_check -o inline:"test\n" \
		pkg -C ./pkg.conf rquery -e "%n == test" "%n"
	atf_check -o empty \
		pkg -C ./pkg.conf rquery -e "%n != test" "%n"
	atf_check -o inline:"test\n" \
		pkg -C ./pkg.conf rquery -e "%n == test" "%n" test
	atf_check -o empty \
		  -s exit:1 \
		pkg -C ./pkg.conf rquery -e "%n != test" "%n" test
	atf_check -o empty \
		  -s exit:1 \
		pkg -C ./pkg.conf rquery -e "%n == test" "%n" nottest

	rm -rf repo
	mkdir repo
	cp test-1.0.pkg repo/
	ln -fs test-1.0.pkg ./repo/meh-1.0.pkg

	atf_check -o ignore pkg repo repo
	atf_check -o ignore \
		pkg -C ./pkg.conf update -f
	atf_check -o inline:"test\n" \
		pkg -C ./pkg.conf rquery -a "%n"
}

repo_content_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1.0 "${TMPDIR}"
	atf_check pkg create --format txz -M test.ucl
	atf_check -o ignore pkg repo .
	nb=$(bsdtar -xf packagesite.pkg -O - packagesite.yaml | wc -l)
	[ $nb -eq 1 ] || atf_fail "packagesite has $nb entries instead of 1"
}

repo_extra_fields_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1 "${TMPDIR}"

	atf_check \
		-s exit:0 \
		pkg create -M test.ucl

	cat > meta.ucl << EOF
version = 2;
extra = { foo = "yes"; };
extra = { bar = 123; };
EOF

	atf_check \
		-o ignore \
		-s exit:0 \
		pkg repo --meta-file meta.ucl .

	atf_check -s exit:0 \
		-o match:'extra \{' \
		-o match:'foo = "yes";' \
		-o match:'bar = 123;' \
		-o match:'\}' \
		cat meta.conf
}

repo_filelist_nofiles_body() {
	# A repository holding only packages which install no file must not
	# advertise a file database it does not ship, or the clients would
	# request a file which does not exist.
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1 "${TMPDIR}"
	atf_check -s exit:0 pkg create -M test.ucl

	atf_check -o ignore -e empty -s exit:0 pkg repo -l .

	atf_check -s exit:0 -o not-match:'^filesdb' cat meta.conf
	atf_check -s exit:1 test -f filesdb.pkg
}

repo_filelist_data_body() {
	# The data catalog (data.pkg) must not contain file lists or
	# directories regardless of --list-files; -l only generates the
	# separate packed file listing (filesdb.pkg).
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1 "${TMPDIR}"
	cat << EOF >> test.ucl
files: {
    ${TMPDIR}/usr/local/bin/mybin: "",
}
directories: {
    ${TMPDIR}/usr/local/bin: {uname: root, gname: wheel, perm: 0755}
}
EOF
	mkdir -p usr/local/bin
	touch usr/local/bin/mybin

	atf_check -s exit:0 pkg create -M test.ucl

	# With --list-files: data has no files/directories, but the packed
	# listing does list the file.
	atf_check -o ignore -e empty -s exit:0 pkg repo -l .
	atf_check -s exit:0 \
		-o not-match:'"files":' \
		-o not-match:'"directories":' \
		sh -c 'bsdtar -xf data.pkg -O - data'
	atf_check -s exit:0 -o match:'files.db' \
		sh -c 'bsdtar -tf filesdb.pkg'
	atf_check -s exit:0 -o match:'PKGFDB1' \
		sh -c 'bsdtar -xf filesdb.pkg -O - files.db | head -c 8'

	# Without --list-files: data still has no files/directories.
	atf_check -o ignore -e empty -s exit:0 pkg repo .
	atf_check -s exit:0 \
		-o not-match:'"files":' \
		-o not-match:'"directories":' \
		sh -c 'bsdtar -xf data.pkg -O - data'
}
