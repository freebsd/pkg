// An allocation (malloc(3) or the x* wrappers) is not matched by a free(3)
// before an error return.
//
// This file has been modified for pkgng, in particular the `when' conditions
// are to be adapted when needed.
//
// Confidence: Moderate
// Copyright: (C) Gilles Muller, Julia Lawall, EMN, INRIA, DIKU.  GPLv2.
// URL: http://coccinelle.lip6.fr/rules/alloc_free.html
// Options:

@r exists@
local idexpression n;
statement S1,S2;
expression E, E1;
expression *ptr != NULL;
type T;
position p1,p2;
identifier release =~ "^(?:free|pkg_free|pkgdb_close|pkgdb_it_free|hash_destroy|sb_fini)$";
@@

(
if ((n = malloc@p1(...)) == NULL) S1
|
n = \(malloc@p1\|xmalloc@p1\|xcalloc@p1\|xstrdup@p1\|xstrndup@p1\)(...)
)
... when != release((T)n)
    when != if (...) { <+... release((T)n) ...+> } else S2
    when != true n == NULL  || ...
    when != n = (T)E
    when != E = (T)n
    when != vec_push(E, n)
    when != hash_add(E, E1, n, ...)
(
  return \(0\|<+...n...+>\|ptr\);
|
return@p2 ...;
)

@script:python@
p1 << r.p1;
p2 << r.p2;
@@

cocci.print_main("",p1)
cocci.print_sec("return",p2)
