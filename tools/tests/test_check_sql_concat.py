#!/usr/bin/env python3
"""Testy lintu R3-17 (tools/check_sql_concat.py) poza jego --selftest: warianty skladania SQL, ktore musza byc
zgloszone, dozwolone formy, skanowanie drzewa i znane luki (expectedFailure: gdy luke zamkniemy, test zacznie
"przechodzic nieoczekiwanie" i trzeba zdjac znacznik).

Uzycie: python -I test_check_sql_concat.py
"""
from __future__ import annotations

import contextlib
import importlib.util
import io
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("check_sql_concat", HERE.parent / "check_sql_concat.py")
lint = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(lint)

REL = "server/x/src/a.cpp"


def flagged(src: str, rel: str = REL) -> bool:
    return bool(lint.check_text(rel, src))


class MustFlag(unittest.TestCase):
    CASES = {
        "std::string przed plusem": 'auto q = std::string("SELECT 1 FROM t ") + sfx;',
        "przedrostek u8": 'auto q = u8"SELECT * FROM t WHERE a = " + x;',
        "przedrostek L": 'auto q = L"SELECT * FROM t WHERE a = " + x;',
        "surowy u8R": 'auto q = u8R"(SELECT * FROM t WHERE a = )" + x;',
        "surowy z nawiasem i cudzyslowem": 'auto q = R"x(SELECT )" FROM t)x" + y;',
        "plus w nastepnym wierszu": 'auto q = "SELECT * FROM t WHERE a = "\n  + x;',
        "to_string": 'auto q = "UPDATE t SET a=" + std::to_string(n) + " WHERE id=1";',
        "vformat": 'auto q = std::vformat("SELECT * FROM t WHERE a={}", args);',
        "fmt::format": 'auto q = fmt::format("SELECT {} FROM t", c);',
        "ostringstream": 'void f(){ ss << "SELECT a FROM t WHERE id = " << id; }',
        "sprintf": 'void f(){ sprintf(b, "INSERT INTO t VALUES(%d)", v); }',
        "PRAGMA ze skladaniem": 'auto q = std::string("PRAGMA ") + name;',
        "ATTACH": 'auto q = "ATTACH DATABASE ? AS x" + n;',
        "WITH": 'auto q = "WITH x AS (SELECT 1) " + tail;',
        "male litery na poczatku": 'auto q = "select * from t where id=" + id;',
        "znacznik %lld": 'constexpr auto kQ = "SELECT * FROM t WHERE a = %lld";',
        "znacznik %zu": 'constexpr auto kQ = "SELECT * FROM t WHERE a = %zu";',
        "znacznik %llu": 'constexpr auto kQ = "DELETE FROM t WHERE a = %llu";',
        "znacznik {:d}": 'constexpr auto kQ = "SELECT * FROM t WHERE a = {:d}";',
        "znacznik {0}": 'constexpr auto kQ = "SELECT * FROM t WHERE a = {0}";',
        "znak cudzyslowu w literale znakowym": "auto c = '\"'; auto q = \"SELECT * FROM t WHERE a=\" + x;",
        "uciekniety cudzyslow": 'auto q = "SELECT \\" FROM t WHERE a=" + x;',
        "sqlite3_ w kodzie": "void f(){ sqlite3_step(s); }",
        "sqlite3_stmt jako typ": "void f(sqlite3_stmt* s);",
        "exec_script przez ->": "void f(){ db->exec_script(s); }",
        "exec_script ze spacjami": "void f(){ db . exec_script (s); }",
        "allow bez powodu (same biale znaki)": 'auto q = "SELECT 1 FROM t" + x; // sql-lint-allow:    ',
    }

    def test_each_case_is_flagged(self) -> None:
        for name, src in self.CASES.items():
            with self.subTest(name):
                self.assertTrue(flagged(src), name)


class MustNotFlag(unittest.TestCase):
    CASES = {
        "stala z parametrem": 'constexpr auto kQ = "SELECT a FROM t WHERE id = ?1";',
        "LIKE z procentem na koncu": "auto s = db.prepare(\"SELECT a FROM t WHERE n LIKE 'ab%'\");",
        "JSON w literale SQL": "auto s = db.prepare(\"SELECT json_extract(c, '$.a') FROM t WHERE x = ?1\");",
        "operator ++ i --": 'void f(){ ++i; --j; auto s = db.prepare("SELECT 1"); }',
        "plus tylko w komentarzu": 'auto s = db.prepare("SELECT 1 FROM t"); // a + b',
        "SQL w komentarzu blokowym": '/* "SELECT * FROM t WHERE a" + x */ int a;',
        "komunikat bez SQL": 'auto m = "Brak pliku " + name;',
        "allow z powodem": 'auto q = "PRAGMA user_version = " + n;  // sql-lint-allow: numer z kodu',
        "separator cyfr": "int x = 1'000 + 2;",
        "nazwa sqlite3 bez podkreslenia": "struct sqlite3; sqlite3* h = nullptr;",
        "napis z sqlite3_ w literale": 'auto s = "sqlite3_exec";',
        "ternary w prepare": 'auto s = db.prepare(c ? "SELECT 1 FROM a" : "SELECT 2 FROM b");',
    }

    def test_each_case_is_clean(self) -> None:
        for name, src in self.CASES.items():
            with self.subTest(name):
                self.assertEqual(lint.check_text(REL, src), [], name)


class AllowList(unittest.TestCase):
    def test_wrapper_may_use_raw_api_only_in_listed_files(self) -> None:
        src = "void f(){ sqlite3_exec(a,b,c,d,e); }"
        self.assertFalse(flagged(src, "server/infra/src/sqlite.cpp"))
        self.assertTrue(flagged(src, "server/infra/src/migrations.cpp"))
        self.assertTrue(flagged(src, "server/infra/src/sqlite2.cpp"))
        self.assertTrue(flagged(src, "server/http/src/sqlite.cpp"))

    def test_ddl_scripts_only_in_migrations(self) -> None:
        self.assertFalse(flagged("void f(){ DdlAccess::run(db, s); }", "server/infra/src/migrations.cpp"))
        self.assertTrue(flagged("void f(){ DdlAccess::run(db, s); }", "server/infra/src/schema_0001.cpp"))

    def test_allow_comment_applies_to_one_statement_only(self) -> None:
        src = (
            'auto a = "PRAGMA user_version = " + n;  // sql-lint-allow: numer z kodu\n'
            'auto b = "SELECT * FROM t WHERE x = " + y;\n'
        )
        problems = lint.check_text(REL, src)
        self.assertEqual(len(problems), 1)
        self.assertIn(":2:", problems[0])


class TreeScan(unittest.TestCase):
    BAD = 'auto q = "SELECT * FROM t WHERE a=" + x;\n'

    def _tree(self, files: dict) -> Path:
        root = Path(tempfile.mkdtemp())
        for key in list(lint.SQLITE_API_ALLOW) + list(lint.DDL_ALLOW):
            p = root / key
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text("//\n", encoding="utf-8")
        for rel, text in files.items():
            p = root / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(text, encoding="utf-8")
        return root

    def _run(self, root: Path) -> int:
        with contextlib.redirect_stderr(io.StringIO()), contextlib.redirect_stdout(io.StringIO()):
            return lint.run(root)

    def test_clean_tree_is_ok(self) -> None:
        self.assertEqual(self._run(self._tree({"server/a/src/a.cpp": "int x;\n"})), 0)

    def test_violation_in_each_scanned_extension(self) -> None:
        for ext in (".cpp", ".hpp", ".h", ".cc", ".inl"):
            with self.subTest(ext):
                self.assertEqual(self._run(self._tree({f"server/a/src/a{ext}": self.BAD})), 1)

    def test_tests_directories_are_not_scanned(self) -> None:
        self.assertEqual(self._run(self._tree({"server/a/tests/t.cpp": self.BAD})), 0)

    def test_missing_allowlisted_file_is_a_problem(self) -> None:
        root = self._tree({})
        (root / "server/infra/src/migrations.cpp").unlink()
        self.assertEqual(self._run(root), 1)

    def test_empty_repo_reports_missing_allowlisted_files(self) -> None:
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(self._run(Path(d)), 1)


class ClosedGaps(unittest.TestCase):
    """Luki heurystyki zamkniete w W2 (wczesniej expectedFailure)."""

    def test_sql_literal_then_append_in_next_statement(self) -> None:
        self.assertTrue(flagged('void f(){ std::string q = "SELECT * FROM t WHERE id = "; q.append(id); }'))

    def test_sql_literal_then_plus_assign_in_next_statement(self) -> None:
        self.assertTrue(flagged('void f(){ std::string q = "SELECT * FROM t WHERE id = ";\n q += id; }'))

    def test_sql_variable_then_format_or_strcat(self) -> None:
        self.assertTrue(flagged('void f(){ std::string q("SELECT * FROM t WHERE a = ");\n q = std::format("{}{}", q, x); }'))
        self.assertTrue(flagged('void f(){ char q[] = "SELECT * FROM t WHERE a = ";\n strcat(q, x); }'))

    def test_lowercase_fragment_with_plus(self) -> None:
        self.assertTrue(flagged('void f(){ q += " where id=" + id; }'))

    def test_quoted_sqlite_include(self) -> None:
        self.assertTrue(flagged('#include "sqlite3.h"\nint x;'))

    def test_allow_marker_inside_string_literal_must_not_suppress(self) -> None:
        self.assertTrue(flagged('auto q = "SELECT * FROM t WHERE a = " + x + " sql-lint-allow: x";'))

    def test_other_cpp_extensions_are_scanned(self) -> None:
        for ext in (".cc", ".cxx", ".inl", ".ipp", ".hh", ".hxx", ".c"):
            self.assertIn(ext, lint.EXTENSIONS, ext)

    def test_libs_are_scanned_and_only_target_level_tests_skipped(self) -> None:
        bad = 'auto q = "SELECT * FROM t WHERE a=" + x;\n'
        t = TreeScan()
        self.assertEqual(t._run(t._tree({"libs/x/src/a.cpp": bad})), 1)
        self.assertEqual(t._run(t._tree({"libs/x/tests/a.cpp": bad})), 0)
        # `tests` glebiej w drzewie (np. src/tests) nie wylacza skanowania.
        self.assertEqual(t._run(t._tree({"server/x/src/tests/a.cpp": bad})), 1)


if __name__ == "__main__":
    unittest.main(verbosity=1)
