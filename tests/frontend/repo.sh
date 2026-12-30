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
	repo_filelist_nofiles \
	repo_filelist_meta \
	repo_filelist_unadvertised \
	repo_hash_regenerate \
	repo_hash_root \
	repo_hash_dirname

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

# Create in repo/ a package which installs a file
filelist_new_pkg() {
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1 "${TMPDIR}"
	echo "files: { ${TMPDIR}/plop: \"\" }" >> test.ucl
	touch plop
	mkdir repo
	atf_check pkg create -M test.ucl -o repo
}

repo_filelist_meta_body() {
	# --list-files publishes the listing even if the meta file does not
	# name it, and only --list-files does
	filelist_new_pkg

	echo "version = 2;" > meta.ucl
	atf_check -o ignore pkg repo -l -m meta.ucl -o list repo
	atf_check \
		-o match:'^filesdb = "files.db";' \
		-o match:'^filesdb_archive = "filesdb";' \
		cat list/meta.conf
	atf_check -o match:'^files.db$' bsdtar -tf list/filesdb.pkg
	atf_check -s exit:1 test -e list/files

	atf_check -o ignore pkg repo -m meta.ucl -o nolist repo
	atf_check -o not-match:'^filesdb' cat nolist/meta.conf

	# The archive may be the only one to be given a name
	echo 'filesdb_archive = "mylist";' >> meta.ucl
	atf_check -o ignore pkg repo -l -m meta.ucl -o named repo
	atf_check \
		-o match:'^filesdb = "files.db";' \
		-o match:'^filesdb_archive = "mylist";' \
		cat named/meta.conf
	atf_check -o match:'^files.db$' bsdtar -tf named/mylist.pkg
}

repo_filelist_unadvertised_body() {
	# The clients do not ask for a listing the repository does not
	# advertise, even if there is one under the default names
	filelist_new_pkg
	atf_check -o ignore pkg repo -l repo
	cat > pkg.conf << EOF
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo, rwhich_database: true }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf update -f
	atf_check test -e repos/local/files.db

	rm -r repos
	sed '/^filesdb/d' repo/meta.conf > meta.conf
	mv meta.conf repo/meta.conf
	atf_check -o ignore pkg -C ./pkg.conf update -f
	atf_check test -e repos/local/db
	atf_check -s exit:1 test -e repos/local/files.db
}

# Create the package $1 in the repository $2 and hash the repository
hash_add_pkg() {
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg $1 $1 1 "${TMPDIR}"
	atf_check pkg create -M $1.ucl -o $2
	atf_check -o ignore pkg repo --hash --symlink $2
}

# The packages of the repository $1 are recorded in its Hashed/, and can be
# fetched
hash_check_repo() {
	cat > pkg.conf << EOF
PKG_DBDIR=${TMPDIR}
PKG_CACHEDIR=${TMPDIR}/cache
REPOS_DIR=[]
repositories: {
	local: { url : file://$1 }
}
EOF
	atf_check \
		-o match:'"repopath":"(\./)?Hashed/test-1~' \
		-o not-match:"Hashed/Hashed" \
		bsdtar -xOf $1/data.pkg data
	atf_check -o ignore pkg -C ./pkg.conf update -f
	atf_check -o ignore pkg -C ./pkg.conf fetch -y -a
}

# Hashing a repository again does not hash its packages twice
repo_hash_regenerate_body() {
	mkdir repo
	hash_add_pkg test ${TMPDIR}/repo
	hash_add_pkg other ${TMPDIR}/repo
	hash_check_repo ${TMPDIR}/repo
}

# The repository may be stored in a directory named Hashed itself
repo_hash_root_body() {
	mkdir Hashed
	hash_add_pkg test ${TMPDIR}/Hashed
	hash_add_pkg other ${TMPDIR}/Hashed
	atf_check -o match:"^test-1~" ls Hashed/Hashed
	hash_check_repo ${TMPDIR}/Hashed
}

# Only the directories named Hashed are hash directories
repo_hash_dirname_body() {
	mkdir -p Hashed-repo/All
	hash_add_pkg test ${TMPDIR}/Hashed-repo/All
	atf_check -o match:"^test-1~" ls Hashed-repo/All/Hashed
	atf_check -s exit:1 test -e Hashed
	hash_check_repo ${TMPDIR}/Hashed-repo/All
}
