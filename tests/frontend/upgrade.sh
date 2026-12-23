#! /usr/bin/env atf-sh

. $(atf_get_srcdir)/test_environment.sh

tests_init \
	upgrade_not_installed \
	issue1881 \
	issue1881_newdep \
	three_digit_revision \
	dual_conflict \
	file_become_dir \
	dir_become_file \
	dir_is_symlink_to_a_dir \
	vital \
	vital_force \
	vital_force_cant_remove \
	upgrade_with_dependency \
	upgrade_glob_abi_os \
	upgrade_glob_abi_version \
	upgrade_glob_abi_arch \
	upgrade_autoremove \
	upgrade_autoremove_flag \
	symlink_to_dir_upgrade \
	newpkgversion_two_repos \
	multirepo_no_unrequested \
	multirepo_new_dependency \
	new_dep_explained \
	upgrade_disabled_repo \
	upgrade_all_disabled_repos \
	upgrade_vulnerable \
	upgrade_options_changed \
	upgrade_options_added_removed \
	no_remove \
	never_remove \
	confirm_removal \
	hold_back \
	hold_back_force \
	hold_back_shlib \
	removal_automatic \
	multiple_versions \
	fetch_only \
	vital_no_reinstall

# bar-1.0 owns ${TMPDIR}/file1 and is installed, either explicitly or, when no
# is passed as first argument, as an automatic package.  The repository then
# offers bar1-1.1, which owns the same file and is requested explicitly:
# installing it cannot be given up, so bar-1.0 has to go.
removal_setup() {
	explicit_bar="${1:-yes}"

	echo "bar-1.0" > file1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg bar bar 1.0 "${TMPDIR}"
	cat << EOF >> bar.ucl
files: {
	${TMPDIR}/file1: "",
}
EOF

	atf_check -o empty -e empty -s exit:0 pkg create -M ./bar.ucl -o ./repo/

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		-e empty -s exit:0 pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf update -f

	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf install -y bar
	if [ "${explicit_bar}" != "yes" ]; then
		atf_check -o ignore -s exit:0 pkg -C ./pkg.conf set -y -A 1 bar
	fi

	rm -fr repo
	echo "bar-1.1" > file1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg bar1 bar1 1.1 "${TMPDIR}"
	cat << EOF >> bar1.ucl
files: {
	${TMPDIR}/file1: "",
}
EOF

	atf_check -o empty -e empty -s exit:0 pkg create -M ./bar1.ucl -o ./repo/

	atf_check -o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		-e empty -s exit:0 pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf update -f
}

# A repository where upgrading foo brings a new bar1 which conflicts with the
# installed bar, both being non-automatic: the upgrade of foo has to be held
# back rather than removing a package that the user installed.
hold_back_setup() {
	echo "bar-1.0" > file1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg bar bar 1.0 "${TMPDIR}"
	cat << EOF >> bar.ucl
files: {
	${TMPDIR}/file1: "",
}
EOF

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg foo foo 1.0 "${TMPDIR}"
	cat << EOF >> foo.ucl
deps: {
	bar: {
		origin: "bar",
		version: "1.0"
	}
}
EOF

	atf_check -o empty -e empty -s exit:0 pkg create -M ./bar.ucl -o ./repo/
	atf_check -o empty -e empty -s exit:0 pkg create -M ./foo.ucl -o ./repo/

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		-e empty -s exit:0 pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf update -f

	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf install -y bar
	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf install -y foo

	rm -fr repo
	echo "bar-1.1" > file1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg bar1 bar1 1.1 "${TMPDIR}"
	cat << EOF >> bar1.ucl
files: {
	${TMPDIR}/file1: "",
}
EOF

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg foo foo 1.0_1 "${TMPDIR}"
	cat << EOF >> foo.ucl
deps: {
	bar1: {
		origin: "bar1",
		version: "1.1"
	}
}
EOF

	atf_check -o empty -e empty -s exit:0 pkg create -M ./bar1.ucl -o ./repo/
	atf_check -o empty -e empty -s exit:0 pkg create -M ./foo.ucl -o ./repo/

	atf_check -o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		-e empty -s exit:0 pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf update -f
}

removal_automatic_body() {
	# Here bar is automatic: removing it needs no extra confirmation and is
	# not reported as an explicit removal
	removal_setup no

	printf 'y\n' | atf_check \
		-o match:"1 package\\(s\\) will be REMOVED by this operation" \
		-o not-match:"installed explicitly" \
		-o not-match:"Confirm their removal" \
		-e ignore \
		-s exit:0 \
		pkg -C ./pkg.conf install bar1

	# pkg info with no pattern also prints the comment: do not anchor
	atf_check -o not-match:"bar-1.0" -o match:"bar1-1.1" \
		-e ignore -s exit:0 pkg -C ./pkg.conf info
}

# Upgrading foo would remove bar, which was installed explicitly: the upgrade
# of foo is held back instead, and the user is told about it.
hold_back_body() {
	hold_back_setup

	atf_check \
		-o match:"foo-1.0_1 is held back to solve the problem" \
		-o not-match:"Installed packages to be REMOVED" \
		-e ignore \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -n -y

	# Nothing was removed, foo was left at its installed version
	atf_check -o match:"^bar-1.0$" -e empty -s exit:0 pkg -C ./pkg.conf info bar
	atf_check -o match:"^foo-1.0$" -e empty -s exit:0 pkg -C ./pkg.conf info foo
}

# Forcing keeps its meaning: the user asked for the operation to happen even
# if it costs a package.
hold_back_force_body() {
	hold_back_setup

	atf_check \
		-o match:"Installed packages to be REMOVED:" \
		-o match:"bar: 1.0 \\(conflicts with bar1-1.1, which is being installed\\)" \
		-e ignore \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -n -y -f
}

# A library changes its soname while a package which links it is no longer in
# the repository: the library cannot be upgraded, so the packages which need
# the new soname are held back.  The report must name the library and the
# package which still needs the old one.
hold_back_shlib_body() {
	atf_skip_on Darwin Not sure how to test this there
	atf_skip_on Linux Not sure how to test this there

	atf_check touch empty.c
	atf_check cc -shared -Wl,-soname=libsndio.so.7.3 empty.c -o libsndio.so.7.3
	atf_check ln -s libsndio.so.7.3 libsndio.so
	atf_check cc -shared -Wl,--no-as-needed -Wl,-soname=libapp.so.1 \
	    empty.c -o libapp.so.1 -lsndio -L.
	atf_check cc -shared -Wl,--no-as-needed -Wl,-soname=libapp2.so.1 \
	    empty.c -o libapp2.so.1 -lsndio -L.

	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg lib lib 1.0 "${TMPDIR}"
	cat << EOF >> lib.ucl
files: {
	${TMPDIR}/libsndio.so.7.3: "",
}
EOF
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg app app 1.0 "${TMPDIR}"
	cat << EOF >> app.ucl
files: {
	${TMPDIR}/libapp.so.1: "",
}
EOF
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg app2 app2 1.0 "${TMPDIR}"
	cat << EOF >> app2.ucl
files: {
	${TMPDIR}/libapp2.so.1: "",
}
deps: {
	app: {
		origin: "app",
		version: "1.0"
	}
}
EOF

	atf_check -o empty -e empty -s exit:0 pkg create -M ./lib.ucl -o ./repo/
	atf_check -o empty -e empty -s exit:0 pkg create -M ./app.ucl -o ./repo/
	atf_check -o empty -e empty -s exit:0 pkg create -M ./app2.ucl -o ./repo/

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF

	atf_check -o ignore -e ignore -s exit:0 pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf update -f
	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf install -y lib app app2

	# The new library has another soname, app is gone from the repository
	# and app2 is rebuilt against the new library.
	rm -fr repo
	atf_check cc -shared -Wl,-soname=libsndio.so.9.0 empty.c -o libsndio.so.9.0
	atf_check ln -sf libsndio.so.9.0 libsndio.so
	atf_check cc -shared -Wl,--no-as-needed -Wl,-soname=libapp2.so.1 \
	    empty.c -o libapp2.so.1 -lsndio -L.

	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg lib lib 2.0 "${TMPDIR}"
	cat << EOF >> lib.ucl
files: {
	${TMPDIR}/libsndio.so.9.0: "",
}
EOF
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg app2 app2 2.0 "${TMPDIR}"
	cat << EOF >> app2.ucl
files: {
	${TMPDIR}/libapp2.so.1: "",
}
deps: {
	app: {
		origin: "app",
		version: "1.0"
	}
}
EOF

	atf_check -o empty -e empty -s exit:0 pkg create -M ./lib.ucl -o ./repo/
	atf_check -o empty -e empty -s exit:0 pkg create -M ./app2.ucl -o ./repo/
	atf_check -o ignore -e ignore -s exit:0 pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf update -f

	atf_check \
		-o match:"lib-2.0 is held back to solve the problem: app-1.0 requires libsndio.so.7.3, which lib-2.0 does not provide" \
		-o match:"app2-2.0 is held back to solve the problem: it requires libsndio.so.9.0, only provided by lib-2.0, which cannot be installed because app-1.0 requires libsndio.so.7.3" \
		-e ignore \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -n -y
}

no_remove_body() {
	removal_setup

	# A dry run always reports the plan, removals included
	atf_check \
		-o match:"Installed packages to be REMOVED:" \
		-o match:"bar: 1.0 \\(conflicts with bar1-1.1, which is being installed\\)" \
		-e ignore \
		-s exit:0 \
		pkg -C ./pkg.conf install -n -y --no-remove bar1

	# bar1 was requested explicitly, so bar has to be removed
	atf_check \
		-o ignore \
		-e match:"bar-1.0 would be removed: conflicts with bar1-1.1, which is being installed" \
		-e match:"--no-remove is set: refusing to remove 1 package" \
		-s exit:1 \
		pkg -C ./pkg.conf install -y --no-remove bar1

	# Nothing was touched
	atf_check -o match:"^bar-1.0$" -e empty -s exit:0 pkg -C ./pkg.conf info bar
}

never_remove_body() {
	removal_setup

	atf_check \
		-o ignore \
		-e match:"bar-1.0 would be removed: conflicts with bar1-1.1, which is being installed" \
		-e match:"NEVER_REMOVE is set: refusing to remove 1 package" \
		-s exit:1 \
		pkg -C ./pkg.conf -o NEVER_REMOVE=YES install -y bar1

	atf_check -o match:"^bar-1.0$" -e empty -s exit:0 pkg -C ./pkg.conf info bar
}

confirm_removal_body() {
	removal_setup

	# Answering yes to the installation and no to the removal of the
	# package that was installed explicitly leaves the system untouched
	printf 'y\nn\n' | atf_check \
		-o match:"1 package\\(s\\) will be REMOVED by this operation, including 1 that you installed explicitly: bar-1.0" \
		-o match:"Confirm their removal\\?" \
		-e ignore \
		-s exit:1 \
		pkg -C ./pkg.conf install bar1

	atf_check -o match:"^bar-1.0$" -e empty -s exit:0 pkg -C ./pkg.conf info bar
}

upgrade_not_installed_body() {
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg present present 1 /usr/local
	atf_check -o ignore pkg register -M present.ucl
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg present present 2 /usr/local
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg absent absent 1 /usr/local
	mkdir repo
	atf_check pkg create -M present.ucl -o repo
	atf_check pkg create -M absent.ucl -o repo
	cat > pkg.conf << EOF
PKG_DBDIR=${TMPDIR}
PKG_CACHEDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF
	atf_check -o ignore pkg -C ./pkg.conf repo ./repo
	atf_check -o ignore pkg -C ./pkg.conf update -f

	for target in "${TMPDIR}/repo/absent-1.pkg" absent; do
		atf_check -s exit:1 -o not-match:"up to date" \
		    -e match:"absent is not installed, therefore upgrade is impossible" \
		    pkg -C ./pkg.conf upgrade -Uy "$target"
		# An invalid request must not apply just the valid part.
		atf_check -s exit:1 -o ignore -e match:"absent is not installed" \
		    pkg -C ./pkg.conf upgrade -Uy present "$target"
		atf_check -o inline:"1\n" pkg query "%v" present
		atf_check -s exit:1 pkg info -e absent
	done
	atf_check -o ignore pkg -C ./pkg.conf upgrade -Uy present
	atf_check -o inline:"2\n" pkg query "%v" present
}

issue1881_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg1 pkg_a 1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg2 pkg_a 1_1

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg3 pkg_b 1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg4 pkg_b 1_1

	atf_check \
		-o match:".*Installing.*\.\.\.$" \
		-e empty \
		-s exit:0 \
		pkg register -M pkg1.ucl

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg create -M ./pkg3.ucl

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg create -M ./pkg2.ucl

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg create -M ./pkg4.ucl

	atf_check \
		-o inline:"Creating repository in .:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg repo .

	mkdir repoconf
	cat << EOF > repoconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF

	atf_check \
		-o not-match:"^[[:space:]]+pkg_b: 1$" \
		-e ignore \
		-s exit:0 \
		pkg -o REPOS_DIR="$TMPDIR/repoconf" -o PKG_CACHEDIR="$TMPDIR" upgrade -yx '^pkg_'
}

issue1881_newdep_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg1 pkg_a 1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg2 pkg_a 1_1

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg3 pkg_b 1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg4 pkg_b 1_1

	cat <<EOF >> ./pkg2.ucl
deps: {
	pkg_b: {
		origin: "wedontcare",
		version: "1"
	}
}
EOF

	atf_check \
		-o match:".*Installing.*\.\.\.$" \
		-e empty \
		-s exit:0 \
		pkg register -M pkg1.ucl

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg create -M ./pkg3.ucl

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg create -M ./pkg2.ucl

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg create -M ./pkg4.ucl

	atf_check \
		-o inline:"Creating repository in .:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg repo .

	mkdir repoconf
	cat << EOF > repoconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF

	atf_check \
		-o match:"^[[:space:]]+pkg_b: 1_1 \\(required by pkg_a\\)$" \
		-e ignore \
		-s exit:0 \
		pkg -o REPOS_DIR="$TMPDIR/repoconf" -o PKG_CACHEDIR="$TMPDIR" upgrade -yx '^pkg_'
}

three_digit_revision_body() {

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg1 pkg_a 1_90

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg register -M pkg1.ucl

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg pkg1 pkg_a 1_125

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg create -M ./pkg1.ucl

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg repo .

	mkdir repoconf
	cat << EOF > repoconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -o REPOS_DIR="$TMPDIR/repoconf" -o PKG_CACHEDIR="$TMPDIR" upgrade -yx '^pkg_'
	atf_check \
		-o inline:"pkg_a-1_125\n" \
		-e empty \
		-s exit:0 \
		pkg info -q
}

dual_conflict_body()
{
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg-1" "pkg-1" "1"
	echo "${TMPDIR}/file-pkg-1" > plist-1
	echo "entry" > file-pkg-1
	atf_check -s exit:0 pkg create -M pkg-1.ucl -p plist-1

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg-2" "pkg-2" "1"
	echo "${TMPDIR}/file-pkg-2" > plist-2
	echo "entry" > file-pkg-2
	atf_check -s exit:0 pkg create -M pkg-2.ucl -p plist-2

	mkdir repoconf
	cat << EOF > repoconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF

	atf_check \
		-o inline:"Creating repository in .:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg repo .

	mkdir ${TMPDIR}/target
	atf_check \
		pkg -o REPOS_DIR="$TMPDIR/repoconf" -o PKG_CACHEDIR="$TMPDIR" -r ${TMPDIR}/target install -qy pkg-1 pkg-2
	pkg -r ${TMPDIR}/target which ${TMPDIR}/file-pkg-1
	pkg -r ${TMPDIR}/target which ${TMPDIR}/file-pkg-2
	test -f ${TMPDIR}/target/${TMPDIR}/file-pkg-1 || atf_fail "file absent"
	test -f ${TMPDIR}/target/${TMPDIR}/file-pkg-2 || atf_fail "file absent"

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg-1" "pkg-1" "2"
	echo "${TMPDIR}/file-pkg-2" > plist-1
	atf_check -s exit:0 pkg create -M pkg-1.ucl -p plist-1

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg-2" "pkg-2" "2"
	echo "${TMPDIR}/file-pkg-1" > plist-2
	atf_check -s exit:0 pkg create -M pkg-2.ucl -p plist-2

	sleep 1
	atf_check \
		-o inline:"Creating repository in .:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg repo -l .

	atf_check \
		pkg -o REPOS_DIR="$TMPDIR/repoconf" -o PKG_CACHEDIR="$TMPDIR" -r ${TMPDIR}/target update -q

	atf_check \
		pkg -o REPOS_DIR="$TMPDIR/repoconf" -o PKG_CACHEDIR="$TMPDIR" -r ${TMPDIR}/target upgrade -qy

	atf_check \
		-o inline:'pkg-2-2\n' \
		pkg -r ${TMPDIR}/target which -q ${TMPDIR}/file-pkg-1
	atf_check \
		-o inline:'pkg-1-2\n' \
		pkg -r ${TMPDIR}/target which -q ${TMPDIR}/file-pkg-2
}

file_become_dir_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg" "pkg" "1"
	echo "${TMPDIR}/file-pkg-1" > plist-1
	echo "entry" > file-pkg-1
	atf_check pkg create -M pkg.ucl -p plist-1
	mkdir target
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/pkg-1.pkg
	atf_check test -f target/${TMPDIR}/file-pkg-1
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg" "pkg" "2"
	rm file-pkg-1
	mkdir file-pkg-1
	echo entry > file-pkg-1/file
	echo "${TMPDIR}/file-pkg-1/file" > plist-2
	atf_check pkg create -M pkg.ucl -p plist-2
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/pkg-2.pkg
}

dir_become_file_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg" "pkg" "1"
	mkdir file-pkg-1
	echo entry > file-pkg-1/file
	echo "${TMPDIR}/file-pkg-1/file" > plist-1
	atf_check pkg create -M pkg.ucl -p plist-1
	mkdir target
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/pkg-1.pkg
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg" "pkg" "2"
	rm -rf file-pkg-1
	echo entry > file-pkg-1
	echo "${TMPDIR}/file-pkg-1" > plist-2
	atf_check pkg create -M pkg.ucl -p plist-2
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/pkg-2.pkg
}

dir_is_symlink_to_a_dir_body()
{
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg" "pkg" "1"
	mkdir share lib lib/something
	ln -sf ../lib/something share/something
	echo "entry" > lib/something/file
	echo "${TMPDIR}/lib/something/file" > plist-1
	echo "${TMPDIR}/share/something" >> plist-1
	atf_check pkg create -M pkg.ucl -p plist-1
	mkdir target
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/pkg-1.pkg
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg" "pkg" "2"
	rm share/something
	mkdir share/something
	echo "entry" > share/something/file
	echo "${TMPDIR}/lib/something/file" > plist-2
	echo "${TMPDIR}/share/something/file" >> plist-2
	atf_check pkg create -M pkg.ucl -p plist-2
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/pkg-2.pkg
}

vital_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "meta" "mymeta" "1"
	mkdir file-pkg-1
	cat << EOF >> meta.ucl
vital = true;
EOF
	echo entry > file-pkg-1/file
	echo "${TMPDIR}/file-pkg-1/file" > plist-1
	atf_check pkg create -M meta.ucl -p plist-1
	mkdir target
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/mymeta-1.pkg
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "plop" "myplop" "1"
	atf_check pkg create -M plop.ucl
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/myplop-1.pkg
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "plop" "myplop" "2"
	echo "${TMPDIR}/file-pkg-1/file" > plist-2
	atf_check pkg create -M plop.ucl -p plist-2
	mkdir repoconf
	cat << EOF > repoconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF

	rm ${TMPDIR}/mymeta-1.pkg
	atf_check -o ignore pkg repo .
	atf_check -o ignore pkg -o REPOS_DIR="$TMPDIR/repoconf" -r ${TMPDIR}/target -o PKG_CACHEDIR="$TMPDIR" update
	OUTPUT="Updating local repository catalogue...
local repository is up to date.
All repositories are up to date.
Checking for upgrades (1 candidates):  done
Processing candidates (1 candidates):  done
Checking integrity... done (1 conflicting)
  - myplop-2 conflicts with mymeta-1 on ${TMPDIR}/file-pkg-1/file
myplop-2 is held back to solve the problem
Checking integrity... done (0 conflicting)
Your packages are up to date.
"
	ERROR=""
	atf_check -o inline:"${OUTPUT}" -e inline:"${ERROR}" -s exit:0 pkg -o REPOS_DIR="$TMPDIR/repoconf" -r ${TMPDIR}/target -o PKG_CACHEDIR="$TMPDIR" upgrade -y
}

vital_force_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "meta" "mymeta" "1"
	mkdir file-pkg-1
	cat << EOF >> meta.ucl
vital = true;
EOF
	echo entry > file-pkg-1/file
	echo "${TMPDIR}/file-pkg-1/file" > plist-1
	atf_check pkg create -M meta.ucl -p plist-1
	mkdir target
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/mymeta-1.pkg
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "plop" "myplop" "1"
	atf_check pkg create -M plop.ucl
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/myplop-1.pkg
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "plop" "myplop" "2"
	echo "${TMPDIR}/file-pkg-1/file" > plist-2
	atf_check pkg create -M plop.ucl -p plist-2
	mkdir repoconf
	cat << EOF > repoconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF

	atf_check -o ignore pkg repo .
	atf_check -o ignore pkg -o REPOS_DIR="$TMPDIR/repoconf" -r ${TMPDIR}/target -o PKG_CACHEDIR="$TMPDIR" update
	OUTPUT="Updating local repository catalogue...
local repository is up to date.
All repositories are up to date.
Checking integrity... done (1 conflicting)
  - myplop-2 conflicts with mymeta-1 on ${TMPDIR}/file-pkg-1/file
Checking integrity... done (0 conflicting)
The following 2 package(s) will be affected (of 0 checked):

Installed packages to be UPGRADED:
	myplop: 1 -> 2

Installed packages to be REMOVED:
	mymeta: 1 (conflicts with myplop-2, which is being installed)

Number of packages to be removed: 1
Number of packages to be upgraded: 1
${JAILED}[1/2] Deinstalling mymeta-1...
${JAILED}[1/2] Deleting files for mymeta-1:  done
${JAILED}[2/2] Upgrading myplop from 1 to 2...
${JAILED}[2/2] Extracting myplop-2:  done
"
	ERROR=""
	atf_check -o inline:"${OUTPUT}" -e inline:"${ERROR}" -s exit:0 pkg -o REPOS_DIR="$TMPDIR/repoconf" -r ${TMPDIR}/target -o PKG_CACHEDIR="$TMPDIR" upgrade -fy myplop
}

vital_force_cant_remove_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "meta" "mymeta" "1"
	mkdir file-pkg-1
	cat << EOF >> meta.ucl
vital = true;
EOF
	echo entry > file-pkg-1/file
	echo "${TMPDIR}/file-pkg-1/file" > plist-1
	atf_check pkg create -M meta.ucl -p plist-1
	mkdir target
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/mymeta-1.pkg
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "plop" "myplop" "1"
	atf_check pkg create -M plop.ucl
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/myplop-1.pkg
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "plop" "myplop" "2"
	echo "${TMPDIR}/file-pkg-1/file" > plist-2
	atf_check pkg create -M plop.ucl -p plist-2
	mkdir repoconf
	cat << EOF > repoconf/repo.conf
local: {
	url: file:///$TMPDIR,
	enabled: true
}
EOF

	atf_check -o ignore pkg repo .
	atf_check -o ignore pkg -o REPOS_DIR="$TMPDIR/repoconf" -r ${TMPDIR}/target -o PKG_CACHEDIR="$TMPDIR" update
	OUTPUT="Updating local repository catalogue...
local repository is up to date.
All repositories are up to date.
Checking integrity... done (1 conflicting)
  - myplop-2 conflicts with mymeta-1 on ${TMPDIR}/file-pkg-1/file
myplop-2 is held back to solve the problem
Checking integrity... done (0 conflicting)
Your packages are up to date.
"
	ERROR=""
	atf_check -o inline:"${OUTPUT}" -e inline:"${ERROR}" -s exit:0 pkg -o REPOS_DIR="$TMPDIR/repoconf" -r ${TMPDIR}/target -o PKG_CACHEDIR="$TMPDIR" -o FORCE_CAN_REMOVE_VITAL=NO upgrade -fy myplop
}

upgrade_with_dependency_body() {
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testa" "testa" "1.0"
	atf_check pkg create -M testa.ucl -o ./repo

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testb" "testb" "1.0"
	cat << EOF >> testb.ucl
deps: {
	testa: {
		origin: "testa",
	}
}
EOF
	atf_check pkg create -M testb.ucl -o ./repo

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF
	atf_check \
		-o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg -C ./pkg.conf repo ./repo

	atf_check \
		-o ignore \
		-s exit:0 \
		pkg -C ./pkg.conf update -f

	atf_check \
		pkg -C ./pkg.conf install -qy testb

	rm -r ./repo

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testa" "testa" "2.0"
	atf_check pkg create -M testa.ucl -o ./repo

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testb" "testb" "2.0"
	cat << EOF >> testb.ucl
deps: {
	testa: {
		origin: "testa",
	}
}
EOF
	atf_check pkg create -M testb.ucl -o ./repo

	atf_check \
		-o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg -C ./pkg.conf repo ./repo

	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C ./pkg.conf update -f

OUTPUT="Updating local repository catalogue...
local repository is up to date.
All repositories are up to date.
Checking for upgrades (2 candidates):  done
Processing candidates (2 candidates):  done
Checking integrity... done (0 conflicting)
The following 2 package(s) will be affected (of 0 checked):

Installed packages to be UPGRADED:
	testa: 1.0 -> 2.0
	testb: 1.0 -> 2.0

Number of packages to be upgraded: 2
${JAILED}[1/2] Upgrading testa from 1.0 to 2.0...
${JAILED}[2/2] Upgrading testb from 1.0 to 2.0...
"

	atf_check \
		-o inline:"${OUTPUT}" \
		-e empty \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -y
}

upgrade_glob_abi_os_body() {
	atf_skip_on Darwin Irrelevant on OSX

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testa" "testa" "1.0" "/"
	cc -shared -Wl,-soname=libtesta.so.2 -o libtesta.so.2
	ln -s libtesta.so.2 libtesta.so
	cc -shared -Wl,-rpath=${TMPDIR} -L. -ltesta -o dep.so

	cat << EOF >> testa.ucl
shlibs_provided: [ "libtesta.so.2" ]
files: {
${TMPDIR}/libtesta.so.2: ""
}
EOF
	atf_check pkg create -M testa.ucl -o ./repo
	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testb" "testb" "2.0"
	cat << EOF >> testb.ucl
shlibs_required: [ "libtesta.so.2" ]
files: {
	${TMPDIR}/dep.so: ""
}
EOF
	atf_check pkg create -M testb.ucl -o ./repo

	atf_check \
		-o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		pkg -C ./pkg.conf repo ./repo

	atf_check \
		-o ignore \
		pkg -C ./pkg.conf update -f

	atf_check \
		pkg -C ./pkg.conf install -qy testb
}

upgrade_glob_abi_version_body() {
	atf_skip_on Darwin Irrelevant on OSX

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testa" "testa" "1.0" "/" "${OS}:*"
	cc -shared -Wl,-soname=libtesta.so.2 -o libtesta.so.2
	ln -s libtesta.so.2 libtesta.so
	cc -shared -Wl,-rpath=${TMPDIR} -L. -ltesta -o dep.so

	cat << EOF >> testa.ucl
shlibs_provided: [ "libtesta.so.2" ]
files: {
${TMPDIR}/libtesta.so.2: ""
}
EOF
	atf_check pkg create -M testa.ucl -o ./repo
	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testb" "testb" "2.0"
	cat << EOF >> testb.ucl
shlibs_required: [ "libtesta.so.2" ]
files: {
	${TMPDIR}/dep.so: ""
}
EOF
	atf_check pkg create -M testb.ucl -o ./repo

	atf_check \
		-o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		pkg -C ./pkg.conf repo ./repo

	atf_check \
		-o ignore \
		pkg -C ./pkg.conf update -f

	atf_check \
		pkg -C ./pkg.conf install -qy testb
}

upgrade_glob_abi_arch_body() {
	atf_skip_on Darwin Irrelevant on OSX
	atf_skip_on Linux the versioning does not work for linux

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testa" "testa" "1.0" "/" "${OS}:16:*"
	cc -shared -Wl,-soname=libtesta.so.2 -o libtesta.so.2
	ln -s libtesta.so.2 libtesta.so
	cc -shared -Wl,-rpath=${TMPDIR} -L. -ltesta -o dep.so

	cat << EOF >> testa.ucl
shlibs_provided: [ "libtesta.so.2" ]
files: {
${TMPDIR}/libtesta.so.2: ""
}
EOF
	atf_check pkg create -M testa.ucl -o ./repo
	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testb" "testb" "2.0" "/" "${OS}:16:*"
	cat << EOF >> testb.ucl
shlibs_required: [ "libtesta.so.2" ]
files: {
	${TMPDIR}/dep.so: ""
}
EOF
	atf_check pkg create -M testb.ucl -o ./repo

	atf_check \
		-o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		pkg -C ./pkg.conf repo ./repo

	atf_check \
		-o ignore \
		-e ignore \
		pkg -o IGNORE_OSVERSION=yes -o ABI=${OS}:16:amd64 -o OSVERSION=1600000 -C ./pkg.conf update -f

	atf_check \
		-e ignore \
		pkg -o IGNORE_OSVERSION=yes -o ABI=${OS}:16:amd64 -o OSVERSION=1600000 -C ./pkg.conf install -qy testb
}

upgrade_autoremove_body() {
	# Install master v1 with olddep as automatic dependency
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "olddep" "olddep" "1.0"
	atf_check -o ignore pkg register -A -M olddep.ucl

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "master" "master" "1.0"
	cat << EOF >> master.ucl
deps: {
	olddep {
		origin: olddep,
		version: "1.0"
	}
}
EOF
	atf_check -o ignore pkg register -M master.ucl

	# Create master v2 in repo (no longer depends on olddep)
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "master2" "master" "2.0"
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

	# Upgrade: master 1.0 -> 2.0, olddep should be autoremoved
	atf_check \
		-o match:"Upgrading master" \
		-o match:"Deinstalling olddep" \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -y

	atf_check -s exit:0 pkg info -e master
	atf_check -s exit:1 pkg info -e olddep
}

upgrade_autoremove_flag_body() {
	# Same but with --autoremove flag instead of config
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "olddep" "olddep" "1.0"
	atf_check -o ignore pkg register -A -M olddep.ucl

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "master" "master" "1.0"
	cat << EOF >> master.ucl
deps: {
	olddep {
		origin: olddep,
		version: "1.0"
	}
}
EOF
	atf_check -o ignore pkg register -M master.ucl

	# Create master v2 in repo (no longer depends on olddep)
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "master2" "master" "2.0"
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

	# Upgrade with --autoremove: olddep should be removed
	atf_check \
		-o match:"Upgrading master" \
		-o match:"Deinstalling olddep" \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -y --autoremove

	atf_check -s exit:0 pkg info -e master
	atf_check -s exit:1 pkg info -e olddep
}

symlink_to_dir_upgrade_body() {
	# PR #2041: when v1 has a symlink and v2 replaces it with a real
	# directory containing files, pkg should remove the symlink before
	# renaming the temporary directory into place.

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg" "pkg" "1"
	mkdir -p base
	echo "content" > base/file
	ln -s ../base errors-mx
	echo "${TMPDIR}/base/file" > plist-1
	echo "${TMPDIR}/errors-mx" >> plist-1
	atf_check pkg create -M pkg.ucl -p plist-1
	mkdir target
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/pkg-1.pkg

	# Verify symlink was installed
	atf_check test -L target/${TMPDIR}/errors-mx

	# v2: replaces symlink with a real directory containing a file
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg" "pkg" "2"
	rm errors-mx
	mkdir errors-mx
	echo "new content" > errors-mx/newfile
	echo "${TMPDIR}/errors-mx/newfile" > plist-2
	atf_check pkg create -M pkg.ucl -p plist-2

	# Upgrade: should succeed despite symlink existing at target
	atf_check \
		-o ignore \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}" -r ${TMPDIR}/target install -Uy ${TMPDIR}/pkg-2.pkg

	# Verify the directory replaced the symlink
	atf_check test -d target/${TMPDIR}/errors-mx
	atf_check test -f target/${TMPDIR}/errors-mx/newfile
}

newpkgversion_two_repos_body() {
	# Issue #2023: when two repos provide the same newer version of "pkg",
	# pkg upgrade could loop forever because newpkgversion was not reset
	# when the solver found nothing to do.

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg1" "pkg" "1.0"
	atf_check -o ignore pkg register -M pkg1.ucl

	# Create two repos, both with pkg 2.0
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "pkg2" "pkg" "2.0"
	atf_check pkg create -M pkg2.ucl -o ./repo1
	atf_check pkg create -M pkg2.ucl -o ./repo2

	atf_check -o ignore pkg repo ./repo1
	atf_check -o ignore pkg repo ./repo2

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	repo1: { url : file://${TMPDIR}/repo1 }
	repo2: { url : file://${TMPDIR}/repo2 }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf update -f

	# This must not loop forever; should exit 0
	atf_check \
		-o ignore \
		-e empty \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -y
}

new_dep_explained_body()
{
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testa" "testa" "1.0"
	atf_check pkg create -M testa.ucl -o ./repo

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testb" "testb" "1.0"
	atf_check pkg create -M testb.ucl -o ./repo

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	local: { url : file://${TMPDIR}/repo }
}
EOF
	atf_check \
		-o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg -C ./pkg.conf repo ./repo

	atf_check \
		-o ignore \
		-s exit:0 \
		pkg -C ./pkg.conf update -f

	atf_check \
		pkg -C ./pkg.conf install -qy testb

	rm -r ./repo

	atf_check pkg create -M testa.ucl -o ./repo

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg "testb" "testb" "2.0"
	cat << EOF >> testb.ucl
deps: {
	testa: {
		origin: "testa",
	}
}
EOF
	atf_check pkg create -M testb.ucl -o ./repo

	atf_check \
		-o inline:"Creating repository in ./repo:  done\nPacking files for repository:  done\n" \
		-e empty \
		-s exit:0 \
		pkg -C ./pkg.conf repo ./repo

	atf_check \
		-o ignore \
		-s exit:0 \
		pkg -C ./pkg.conf update -f

	# the upgrade brings a new dependency in, the summary says which
	# package requires it
	atf_check \
		-o match:"testa: 1.0 \\(required by testb\\)" \
		-e empty \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -n -y
}

multirepo_no_unrequested_body()
{
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg clibs clibs 1.0
	echo 'provides: [ zzz ]' >> clibs.ucl
	atf_check -o ignore pkg register -M clibs.ucl

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg foo foo 1.0
	echo 'requires: [ zzz ]' >> foo.ucl
	echo 'deps: { clibs { origin: clibs, version: "1.0" } }' >> foo.ucl
	atf_check -o ignore pkg register -M foo.ucl

	mkdir repo1 repo2
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg foo2 foo 2.0
	echo 'requires: [ zzz ]' >> foo2.ucl
	atf_check -o ignore pkg create -M foo2.ucl -o ./repo1

	# gmp also provides zzz and is offered by both repositories
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg gmp gmp 1.0
	echo 'provides: [ zzz ]' >> gmp.ucl
	atf_check -o ignore pkg create -M gmp.ucl -o ./repo1
	atf_check cp repo1/gmp-1.0.pkg repo2/

	atf_check -o ignore pkg repo ./repo1
	atf_check -o ignore pkg repo ./repo2

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	repo1: { url : file://${TMPDIR}/repo1 }
	repo2: { url : file://${TMPDIR}/repo2 }
}
EOF

	atf_check -o ignore pkg -C ./pkg.conf update -f

	# clibs already provides zzz, so gmp must not be installed
	atf_check \
		-o not-match:"gmp" \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -n -y
	atf_check \
		-o match:"foo: 1.0 -> 2.0" \
		-s exit:0 \
		pkg -C ./pkg.conf upgrade -n -y
}

# A package is upgraded to a version which depends on a new package, but a
# lower-priority repository still carries the old version of that package:
# the new dependency must be installed, not silently skipped.
multirepo_new_dependency_body()
{
	mkdir primary secondary

	cat << EOF > pkg.conf
PKG_DBDIR=${TMPDIR}
REPOS_DIR=[]
repositories: {
	primary: {
		url: file://${TMPDIR}/primary,
		priority: 15
	}
	secondary: {
		url: file://${TMPDIR}/secondary,
		priority: 10
	}
}
EOF

	# pkg repo refuses to create an empty repository
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg unrelated unrelated 1.0
	atf_check -o ignore pkg create -M unrelated.ucl -o ./secondary

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg a a 1.0
	atf_check -o ignore pkg create -M a.ucl -o ./primary

	atf_check -o ignore pkg repo ./primary
	atf_check -o ignore pkg repo ./secondary
	atf_check -o ignore pkg -C ./pkg.conf update -f
	atf_check -o ignore pkg -C ./pkg.conf install -y a

	# The primary repository moves on: a 1.1 depends on a new package b
	rm -f primary/*
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg a a 1.1
	echo 'deps: { b { origin: b, version: "1.0" } }' >> a.ucl
	atf_check -o ignore pkg create -M a.ucl -o ./primary

	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg b b 1.0
	atf_check -o ignore pkg create -M b.ucl -o ./primary

	# The secondary repository still carries the old a
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkg a_old a 1.0
	atf_check -o ignore pkg create -M a_old.ucl -o ./secondary

	atf_check -o ignore pkg repo ./primary
	atf_check -o ignore pkg repo ./secondary
	atf_check -o ignore pkg -C ./pkg.conf update -f

	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf upgrade -y -U

	# a is upgraded and its new dependency b is installed
	atf_check -o inline:"1.1\n" pkg -C ./pkg.conf query "%v" a
	atf_check -o inline:"1.0\n" pkg -C ./pkg.conf query "%v" b
	atf_check -o ignore -s exit:0 pkg -C ./pkg.conf check -d
}

# Verify that "pkg upgrade -r <repo>" works on a disabled repository,
# as documented in the man page ("irrespective of the configured active
# status").
upgrade_disabled_repo_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"
	atf_check -o ignore pkg register -M test.ucl

	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "2"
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
		-o match:"Upgrading test from 1 to 2" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repos" -o PKG_CACHEDIR="${TMPDIR}" \
		upgrade -y -r myrepo

	atf_check \
		-o inline:"2\n" \
		pkg query "%v" test
}

# Verify that "pkg upgrade -r <repo>" works when ALL repositories are disabled.
upgrade_all_disabled_repos_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"
	atf_check -o ignore pkg register -M test.ucl

	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "2"
	atf_check pkg create -M test.ucl
	atf_check -o ignore pkg repo .

	mkdir repos
	cat <<EOF > repos/repo1.conf
repo1: {
	url: "file://${TMPDIR}",
	enabled: no
}
EOF
	cat <<EOF > repos/repo2.conf
repo2: {
	url: "file://${TMPDIR}",
	enabled: no
}
EOF

	atf_check \
		-o match:"Updating repo1" \
		-s exit:0 \
		pkg -R repos update -r repo1

	atf_check \
		-o match:"Upgrading test from 1 to 2" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repos" -o PKG_CACHEDIR="${TMPDIR}" \
		upgrade -y -r repo1

	atf_check \
		-o inline:"2\n" \
		pkg query "%v" test
}

upgrade_vulnerable_body()
{
	# Install v1 locally
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"
	atf_check -o ignore pkg register -M test.ucl

	# Create v1.5 in repo
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1.5"
	atf_check pkg create -M test.ucl
	atf_check -o ignore pkg repo .

	mkdir repoconf
	cat <<EOF > repoconf/repo.conf
local: {
	url: "file://${TMPDIR}",
	enabled: true
}
EOF

	# vuln.xml: test >=1.0 <2.0 is vulnerable
	cat > vuln.xml << 'VULN'
<?xml version="1.0" encoding="utf-8"?>
<vuxml xmlns="http://www.vuxml.org/apps/vuxml-1">
  <vuln vid="test-vuln-001">
    <topic>Test vulnerability</topic>
    <affects>
      <package>
        <name>test</name>
        <range>
          <ge>1.0</ge>
          <lt>2.0</lt>
        </range>
      </package>
    </affects>
    <references>
      <cvename>CVE-2024-00001</cvename>
    </references>
  </vuln>
</vuxml>
VULN

	atf_check -o ignore \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" -o PKG_CACHEDIR="${TMPDIR}" \
		update

	# Upgrade dry-run: should show vulnerability marker on the new version
	atf_check \
		-o match:"\(vulnerable!\)" \
		-o match:"WARNING: 1 package.* have known vulnerabilities" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" -o PKG_CACHEDIR="${TMPDIR}" \
		upgrade -n
}

upgrade_options_changed_body()
{
	# Install v1 with OPT1=on OPT2=off
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"
	cat <<EOF >> test.ucl
options: {
	"OPT1": "on"
	"OPT2": "off"
}
EOF
	atf_check -o ignore pkg register -M test.ucl

	# Create v1 in repo with OPT1=off OPT2=on (same version, options differ)
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"
	cat <<EOF >> test.ucl
options: {
	"OPT1": "off"
	"OPT2": "on"
}
EOF
	atf_check pkg create -M test.ucl
	atf_check -o ignore pkg repo .

	mkdir repoconf
	cat <<EOF > repoconf/repo.conf
local: {
	url: "file://${TMPDIR}",
	enabled: true
}
EOF

	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" update

	# Upgrade dry-run: should show which options changed
	atf_check \
		-o match:"REINSTALL" \
		-o match:"OPT1 \(on -> off\)" \
		-o match:"OPT2 \(off -> on\)" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" upgrade -n
}

upgrade_options_added_removed_body()
{
	# Install v1 with OPT1=on
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"
	cat <<EOF >> test.ucl
options: {
	"OPT1": "on"
}
EOF
	atf_check -o ignore pkg register -M test.ucl

	# Create v1 in repo with OPT2=on (OPT1 removed, OPT2 added)
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg "test" "test" "1"
	cat <<EOF >> test.ucl
options: {
	"OPT2": "on"
}
EOF
	atf_check pkg create -M test.ucl
	atf_check -o ignore pkg repo .

	mkdir repoconf
	cat <<EOF > repoconf/repo.conf
local: {
	url: "file://${TMPDIR}",
	enabled: true
}
EOF

	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" update

	# Upgrade dry-run: should show added/removed options
	atf_check \
		-o match:"REINSTALL" \
		-o match:"OPT1 \(removed\)" \
		-o match:"OPT2 \(added\)" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" upgrade -n
}

# Several versions of the same package are published in a single repository,
# with the intermediate one installed.  The upgrade must pick the newest one,
# never an older one, whatever the order of the catalogue (issue #1757).
multiple_versions_body()
{
	# Install the intermediate version from the repository.
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 0.1.10
	atf_check -o ignore pkg create -M test.ucl
	atf_check -o ignore pkg repo .

	mkdir repoconf
	cat <<EOF > repoconf/repo.conf
local: {
	url: "file://${TMPDIR}",
	enabled: true
}
EOF

	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" update
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" install -y -r local test-0.1.10

	# Publish an older and two newer versions as well.
	rm -f test-0.1.10.pkg
	for v in 0.1.11 0.1.9.1 0.1.10.1; do
		atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test ${v}
		atf_check -o ignore pkg create -M test.ucl
	done
	sleep 1
	atf_check -o ignore pkg repo .
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" update -f

	atf_check \
		-o match:"test: 0.1.10 -> 0.1.11" \
		-o not-match:"0.1.9.1" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" upgrade -n -y

	# With only an older version left, the installed package is kept.
	rm -f ${TMPDIR}/test-0.1.11.pkg ${TMPDIR}/test-0.1.10.1.pkg
	sleep 1
	atf_check -o ignore pkg repo .
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" update -f

	atf_check \
		-o match:"up to date" \
		-o not-match:"0.1.9.1" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" upgrade -n -y
}

# --fetch-only downloads the packages of the transaction but installs
# nothing: the summary and the confirmation must say so (issue #2716).
fetch_only_body()
{
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1.0
	atf_check -o ignore pkg create -M test.ucl
	atf_check -o ignore pkg repo .

	mkdir repoconf
	cat <<EOF > repoconf/repo.conf
local: {
	url: "file://${TMPDIR}",
	enabled: true
}
EOF

	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" update
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" install -y test-1.0

	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg test test 1.1
	atf_check -o ignore pkg create -M test.ucl
	sleep 1
	atf_check -o ignore pkg repo .
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" update -f

	# The summary tells that nothing will be installed nor removed.
	atf_check \
		-o match:"test: 1.0 -> 1.1" \
		-o match:"will only be downloaded" \
		-o not-match:"will free" \
		-o not-match:"will require" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" upgrade -F -n -y

	# The confirmation asks for a download, and the package is not installed
	# when the download is refused.
	atf_check \
		-o match:"Proceed with this download" \
		-s exit:1 \
		sh -c "echo n | pkg -o REPOS_DIR=\"${TMPDIR}/repoconf\" \
		    -o PKG_CACHEDIR=\"${TMPDIR}\" upgrade -F"

	atf_check -o inline:"test-1.0\n" -s exit:0 pkg query '%n-%v' test

	# The same applies to the packages which would be installed.
	atf_check sh ${RESOURCEDIR}/test_subr.sh new_pkg new new 1.0
	atf_check -o ignore pkg create -M new.ucl
	sleep 1
	atf_check -o ignore pkg repo .
	atf_check -o ignore pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" update -f

	atf_check \
		-o match:"new: 1.0" \
		-o match:"will only be downloaded" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/repoconf" \
		-o PKG_CACHEDIR="${TMPDIR}" install -F -n -y new

	atf_check \
		-o match:"Proceed with this download" \
		-s exit:1 \
		sh -c "echo n | pkg -o REPOS_DIR=\"${TMPDIR}/repoconf\" \
		    -o PKG_CACHEDIR=\"${TMPDIR}\" install -F new"

	atf_check -s exit:1 pkg info -e new
}

vital_no_reinstall_body()
{
	# The repository copy of a package was read without its vital flag, so a
	# vital package installed from another build looked like it was losing
	# the flag and was reinstalled for nothing.
	mkdir repo
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkgf vtest_repo vtest vtest/ports 1.0 "${TMPDIR}"
	echo 'vital: true' >> vtest_repo.ucl
	atf_check -o ignore pkg create -M vtest_repo.ucl -o ./repo
	atf_check -o ignore pkg repo ./repo

	# What is installed is another build of the same name and version, so
	# the two are compared, and both of them are vital
	atf_check -s exit:0 sh ${RESOURCEDIR}/test_subr.sh new_pkgf vtest_local vtest vtest/other 1.0 "${TMPDIR}"
	echo 'vital: true' >> vtest_local.ucl
	atf_check -o ignore pkg register -M vtest_local.ucl

	mkdir reposconf
	cat << EOF > reposconf/repo.conf
local: {
	url: file:///${TMPDIR}/repo,
	enabled: true
}
EOF

	atf_check \
		-o not-match:"REINSTALL" \
		-o match:"up to date" \
		-s exit:0 \
		pkg -o REPOS_DIR="${TMPDIR}/reposconf" \
		    -o PKG_CACHEDIR="${TMPDIR}" upgrade -ny
}
