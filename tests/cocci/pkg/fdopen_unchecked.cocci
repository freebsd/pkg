// A file descriptor is passed to fdopen(3) without checking that opening
// it succeeded: fdopen(-1, ...) returns NULL and the stream is then used.
//
// Confidence: High
// Copyright: (C) The pkgng project, see COPYING.

@r exists@
expression fd, E;
position p1, p2;
@@

fd = \(open@p1\|openat@p1\|mkstemp@p1\|mkostemp@p1\|dup@p1\)(...);
... when != fd < 0
    when != fd == -1
    when != fd != -1
    when != fd >= 0
    when != fd = E
(
  \(fd != -1\|fd >= 0\) && <+...fdopen(fd, ...)...+>
|
  fdopen@p2(fd, ...)
)

@script:python@
p1 << r.p1;
p2 << r.p2;
@@

cocci.print_main("open", p1)
cocci.print_sec("fdopen", p2)

@r2 exists@
identifier fd;
type T;
expression E;
position p1, p2;
@@

T fd = \(open@p1\|openat@p1\|mkstemp@p1\|mkostemp@p1\|dup@p1\)(...);
... when != fd < 0
    when != fd == -1
    when != fd != -1
    when != fd >= 0
    when != fd = E
(
  \(fd != -1\|fd >= 0\) && <+...fdopen(fd, ...)...+>
|
  fdopen@p2(fd, ...)
)

@script:python@
p1 << r2.p1;
p2 << r2.p2;
@@

cocci.print_main("open", p1)
cocci.print_sec("fdopen", p2)
