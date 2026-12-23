// Drop the NULL test before a release function which accepts NULL.
//
// Only list functions checked to accept NULL.
//
// Confidence: High
// Copyright: (C) The pkgng project, see COPYING.

@Remove_unnecessary_pointer_checks1@
expression x;
identifier release =~ "^(?x)
(?:free
| pkg_free
| pkg_conflict_free
| pkgdb_(?:close|it_free|sqlite_it_free)
| free_file_attr
| hash_destroy
| sb_fini
)$";
@@
-if (\(x != 0 \| x != NULL\))
    release(x);

@Remove_unnecessary_pointer_checks2@
expression x;
identifier release =~ "^(?x)
(?:free
| pkg_free
| pkg_conflict_free
| pkgdb_(?:close|it_free|sqlite_it_free)
| free_file_attr
| hash_destroy
| sb_fini
)$";
@@
-if (\(x != 0 \| x != NULL\)) {
    release(x);
    x = \(0 \| NULL\);
-}

@Remove_unnecessary_pointer_checks3@
expression a, b;
identifier release =~ "^(?x)
(?:free
| pkg_free
| pkg_conflict_free
| pkgdb_(?:close|it_free|sqlite_it_free)
| free_file_attr
| hash_destroy
| sb_fini
)$";
@@
-if (\(a != 0 \| a != NULL\) && \(b != 0 \| b != NULL\))
+if (a)
    release(b);

@Remove_unnecessary_pointer_checks4@
expression a, b;
identifier release =~ "^(?x)
(?:free
| pkg_free
| pkg_conflict_free
| pkgdb_(?:close|it_free|sqlite_it_free)
| free_file_attr
| hash_destroy
| sb_fini
)$";
@@
-if (\(a != 0 \| a != NULL\) && \(b != 0 \| b != NULL\)) {
+if (a) {
    release(b);
    b = \(0 \| NULL\);
 }
