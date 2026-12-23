// A statement prepared by prepare_sql() is not finalized before a return.
// pkgdb_it_new_sqlite() takes the statement over.
//
// Confidence: Moderate
// Copyright: (C) The pkgng project, see COPYING.

@r exists@
local idexpression stmt;
expression E, E1;
expression *ptr != NULL;
position p1, p2;
@@

stmt = prepare_sql@p1(...);
... when != sqlite3_finalize(stmt)
    when != true stmt == NULL || ...
    when != stmt = E
    when != E = stmt
    when != pkgdb_it_new_sqlite(E1, stmt, ...)
(
  return \(0\|<+...stmt...+>\|ptr\);
|
return@p2 ...;
)

@script:python@
p1 << r.p1;
p2 << r.p2;
@@

cocci.print_main("", p1)
cocci.print_sec("return", p2)
