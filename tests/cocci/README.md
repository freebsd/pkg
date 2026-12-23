> Coccinelle (http://coccinelle.lip6.fr/) is a program matching and
> transformation engine which provides the language SmPL (Semantic Patch
> Language) for specifying desired matches and transformations in C code.

.cocci files in this directory are copied (and some adapted) from
http://coccinelle.lip6.fr/rules/. the pkg directory contains .cocci files
written for pkg.

Installation
============

port:

	# make -C /usr/ports/devel/coccinelle install clean

package:

	# pkg install coccinelle

Usage
=====
From the build directory, apply every rule of this directory, or a single
one (`pkg/` rules included), to libpkg and src:

	% make cocci
	% make 1cocci COCCITEST=pkg/xmalloc.cocci

The rules either rewrite the code, applied in place, or only report what
they find on the output (malloc_free, prepare_finalize, fdopen_unchecked,
cloexec, null_ref...): review each change or report before keeping it.

To only look at what a rule would do, from the pkg's source root (spatch
only keeps the last `-dir`, run it once for _libpkg_ and once for _src_):

	% spatch -I compat -I libpkg -I src -I external/libucl/include \
		-I external/sqlite -I external/yxml -I external/elf \
		-I external/fetch -I external/blake2 -I external/picosat \
		-sp_file ./tests/cocci/$TESTFILE.cocci -dir $DIR

The pkg rules:

- `NELEM.cocci`: use `NELEM()` to count the elements of an array.
- `strieq.cocci`: use `STREQ()` and `STRIEQ()` rather than comparing the
  result of strcmp(3) and strcasecmp(3).
- `delete_if1.cocci`: drop the NULL test before a release function which
  accepts NULL.
- `xmalloc.cocci`: use the wrappers of `xmalloc.h`, which abort on failure,
  and drop the NULL tests of their result.
- `malloc_free.cocci`: report an allocation not freed before an error return.
- `prepare_finalize.cocci`: report a statement prepared with `prepare_sql()`
  not finalized before a return.
- `fdopen_unchecked.cocci`: report a descriptor passed to fdopen(3) without
  checking that opening it succeeded.
- `cloexec.cocci`: report a descriptor or a stream opened without
  close-on-exec, which leaks to the processes pkg forks.
