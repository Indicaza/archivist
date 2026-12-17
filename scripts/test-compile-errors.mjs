// Tests for the compiler error summary used by the Windows CI job.
import assert from "node:assert/strict";
import test from "node:test";
import { formatMarkdown, groupByFile, normalizeFile, parseErrors } from "./compile-errors.mjs";

const msvcLog = [
  "2026-12-17T07:53:22.0638292Z FAILED: [code=2] CMakeFiles/archivist-core.dir/src/Core/Domains/AI/edit_transactions.cpp.obj ",
  "2026-12-17T07:53:22.1138140Z D:\\a\\archivist\\archivist\\frontend\\src\\Core\\Domains\\AI\\edit_transactions.cpp(24): fatal error C1083: Cannot open include file: 'unistd.h': No such file or directory",
  "D:\\a\\archivist\\archivist\\frontend\\src\\Core\\Domains\\Ide\\terminal_sessions.cpp(31,10): error C1083: Cannot open include file: 'pty.h': No such file or directory",
  "D:\\a\\archivist\\archivist\\frontend\\src\\Core\\Domains\\Ide\\terminal_sessions.cpp(220): error C2065: 'pid_t': undeclared identifier",
  "D:\\a\\archivist\\archivist\\frontend\\src\\Core\\Domains\\Ide\\terminal_sessions.cpp(220): error C2065: 'pid_t': undeclared identifier",
  "D:\\a\\archivist\\archivist\\frontend\\src\\Core\\Domains\\Ide\\terminal_sessions.cpp(221): warning C4996: 'strdup': deprecated",
  "archivist-core.lib(edit_transactions.cpp.obj) : error LNK2019: unresolved external symbol fsync",
].join("\r\n");

test("MSVC errors are grouped by repository file, without duplicates or warnings", () => {
  const groups = groupByFile(parseErrors(msvcLog, { root: "D:\\a\\archivist\\archivist" }));
  assert.deepEqual(groups.map((group) => [group.file, group.errors.length]), [
    ["archivist-core.lib", 1],
    ["frontend/src/Core/Domains/AI/edit_transactions.cpp", 1],
    ["frontend/src/Core/Domains/Ide/terminal_sessions.cpp", 2],
  ]);
  const terminal = groups.find((group) => group.file.endsWith("terminal_sessions.cpp"));
  assert.deepEqual(terminal.errors[0], { file: "frontend/src/Core/Domains/Ide/terminal_sessions.cpp", line: 31, code: "C1083", message: "Cannot open include file: 'pty.h': No such file or directory" });
});

test("GCC and Clang errors parse too", () => {
  const errors = parseErrors([
    "/home/runner/work/archivist/archivist/frontend/src/a.cpp:12:5: error: 'x' was not declared in this scope",
    "/Users/runner/work/archivist/archivist/frontend/tests/b_test.cpp:7: fatal error: missing.h: No such file or directory",
    "In file included from x.h:3:",
  ].join("\n"));
  assert.deepEqual(errors.map((error) => [error.file, error.line]), [["frontend/src/a.cpp", 12], ["frontend/tests/b_test.cpp", 7]]);
});

test("the markdown summary is a table with the first error per file", () => {
  const markdown = formatMarkdown(groupByFile(parseErrors(msvcLog)));
  assert.match(markdown, /^4 compiler errors in 3 files\./);
  assert.match(markdown, /\| `frontend\/src\/Core\/Domains\/AI\/edit_transactions\.cpp` \| 1 \| line 24: C1083 Cannot open include file: 'unistd\.h'/);
  assert.equal(formatMarkdown([]), "No compiler errors found.\n");
});

test("paths outside the repository stay as they are, with forward slashes", () => {
  assert.equal(normalizeFile("C:\\Qt\\6.8.3\\include\\QtCore\\qglobal.h"), "C:/Qt/6.8.3/include/QtCore/qglobal.h");
});
