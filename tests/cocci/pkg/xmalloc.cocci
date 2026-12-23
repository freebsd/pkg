// pkg aborts on allocation failures: use the wrappers of xmalloc.h, which
// never return NULL, instead of the libc allocators, and drop the NULL
// tests of their result.
//
// hash.c and sb.c handle the failures themselves and are expected to be
// left alone.
//
// Confidence: High
// Copyright: (C) The pkgng project, see COPYING.

@@
expression E, E1;
@@

(
- malloc(E)
+ xmalloc(E)
|
- calloc(E, E1)
+ xcalloc(E, E1)
|
- realloc(E, E1)
+ xrealloc(E, E1)
|
- strdup(E)
+ xstrdup(E)
|
- strndup(E, E1)
+ xstrndup(E, E1)
)

@@
expression x;
statement S;
@@

x = \(xmalloc\|xcalloc\|xrealloc\|xstrdup\|xstrndup\)(...);
- if (\(x == NULL\|!x\)) S
