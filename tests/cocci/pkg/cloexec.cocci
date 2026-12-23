// pkg forks to run scripts, the sandbox and the fetch helpers: a file
// descriptor or a stream opened without close-on-exec leaks to the child
// processes.  Report the open(2) and openat(2) calls without O_CLOEXEC, and
// the fopen(3) and fdopen(3) calls without the "e" mode.
//
// Some descriptors are meant to be inherited: check each report.
//
// Confidence: Moderate
// Copyright: (C) The pkgng project, see COPYING.

@o@
expression path, flags, fd;
position p;
@@

(
open@p(path, flags, ...)
|
openat@p(fd, path, flags, ...)
)

@script:python@
flags << o.flags;
p << o.p;
@@

if "O_CLOEXEC" not in flags:
	cocci.print_main("no O_CLOEXEC in " + flags, p)

@f@
expression path;
constant char[] mode;
position p;
@@

(
fopen@p(path, mode)
|
fdopen@p(path, mode)
)

@script:python@
mode << f.mode;
p << f.p;
@@

if "e" not in mode.strip('"'):
	cocci.print_main("no \"e\" in mode " + mode, p)
