#!/usr/bin/env python3
"""Lint R3-17: zapytania SQL w kodzie serwera tylko jako literaly z parametrami (heurystyka tekstowa, stdlib).

Skanuje pliki C/C++ (.cpp .hpp .h .cc .cxx .hh .hxx .inl .ipp .c) w server/ i libs/ (pomija tylko katalog `tests`
lezacy bezposrednio pod celem, np. server/infra/tests) i zglasza:
  1. skladanie SQL: instrukcja z literalem wygladajacym na SQL (zaczyna sie od SELECT/INSERT/UPDATE/DELETE/REPLACE/
     CREATE/DROP/ALTER/PRAGMA/WITH/BEGIN/COMMIT/ROLLBACK/ATTACH/VACUUM/REINDEX, albo zawiera FROM/WHERE/JOIN/VALUES/
     ORDER BY/GROUP BY/LIMIT/INTO/HAVING/UNION/OFFSET w dowolnej wielkosci liter, albo slowo AND/OR/SET/IN/LIKE/AS/
     ON/IS/NOT/NULL/BETWEEN razem ze znakiem skladni `= < > ? (`) i jednoczesnie operator `+`, `+=`, `<<`,
     `format(`, `vformat(`, `format_to(`, `sprintf(`, `snprintf(`, `printf(`, `strcat(`, `.append(`, `.insert(`,
     `.replace(`, `.push_back(`, `fmt::`;
  1b. to samo dla zmiennej, do ktorej trafil taki literal: pozniejsza instrukcja budujaca na niej lancuch (jw.);
  2. znaczniki formatowania (`%s`, `%lld`, `{}`, `{0}`, `{:d}`) wewnatrz takiego literalu;
  3. surowe API SQLite (`sqlite3_...`, `#include <sqlite3.h>` lub `"sqlite3.h"`) poza server/infra/src/sqlite.cpp
     (i naglowkiem opakowania);
  4. `exec_script(` i `DdlAccess` (skrypty wielu instrukcji, tylko migracje) poza migrations.cpp / sqlite.*.
Komentarze sa ignorowane, zawartosc literalow (takze surowych z przedrostkami u8R/LR/uR/UR) jest analizowana.
Wyjatek na jedna instrukcje: komentarz `sql-lint-allow: <powod>` (tylko w komentarzu, nie w literale; powod wymagany)
w dowolnym wierszu tej instrukcji. Zapytania ze zmiennymi wartosciami przekazuje sie przez `Statement::bind_*`; typ
`Sql` (consteval) i tak nie skompiluje napisu z czasu dzialania.

Uzycie: check_sql_concat.py <korzen-repozytorium> | --selftest
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

SCAN_DIRS = ("server", "libs")
EXTENSIONS = {".cpp", ".hpp", ".h", ".cc", ".cxx", ".hh", ".hxx", ".inl", ".ipp", ".c"}
# Pliki z prawem do surowego API SQLite i do skryptow wielu instrukcji (plik -> powod).
SQLITE_API_ALLOW = {
    "server/infra/src/sqlite.cpp": "jedyne opakowanie sqlite3_*",
    "server/infra/include/es/srv/infra/sqlite.hpp": "deklaracje wyprzedzajace typow C",
}
DDL_ALLOW = {
    "server/infra/src/migrations.cpp": "silnik migracji",
    "server/infra/src/sqlite.cpp": "implementacja exec_script",
    "server/infra/include/es/srv/infra/sqlite.hpp": "deklaracja exec_script i DdlAccess",
}

SQL_START = re.compile(
    r"^\s*(?:SELECT|INSERT|UPDATE|DELETE|REPLACE|CREATE|DROP|ALTER|PRAGMA|WITH|BEGIN|COMMIT|ROLLBACK|ATTACH|VACUUM|"
    r"REINDEX)\b",
    re.I,
)
# Slowa mocne wystarczaja same; slabe (czeste w zwyklym tekscie) licza sie tylko razem ze znakiem skladni SQL.
SQL_STRONG = re.compile(
    r"\b(?:FROM|WHERE|JOIN|VALUES|ORDER\s+BY|GROUP\s+BY|LIMIT|INTO|HAVING|UNION|OFFSET)\b", re.I
)
SQL_WEAK = re.compile(r"\b(?:AND|OR|SET|IN|LIKE|AS|ON|IS|NOT|NULL|BETWEEN)\b", re.I)
SQL_SYNTAX = re.compile(r"[=<>?(]")
FORMAT_PLACEHOLDER = re.compile(r"%[-+# 0-9.]*(?:hh|h|ll|l|j|z|t)?[sdiuxXfc]|\{\d*(?::[^{}\s]*)?\}")
BUILD_OPERATOR = re.compile(
    r"(?<!\+)\+(?!\+)|<<|"
    r"\b(?:std::)?(?:format|vformat|format_to|format_to_n|sprintf|snprintf|vsnprintf|printf|strcat|strncat|wcscat)"
    r"\s*\(|\.(?:append|insert|replace|push_back)\s*\(|\bfmt::"
)
RAW_SQLITE = re.compile(r"\bsqlite3_\w+")
RAW_INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]sqlite3\.h[>"]', re.M)
DDL_USE = re.compile(r"\bexec_script\s*\(|\bDdlAccess\b")
ALLOW_MARK = re.compile(r"sql-lint-allow:(.*)$")
# Zmienna, do ktorej trafia literal SQL: `x = "..."`, `x = std::string("...")`, `std::string x("...")`.
VAR_ASSIGN = re.compile(r"(\w+)(?:\[\s*\])?\s*=\s*(?:[\w:<>]+\s*[({]\s*)?$")
VAR_CTOR = re.compile(r"\bstring(?:_view)?\s+(\w+)\s*[({]\s*$")
RAW_PREFIXES = ("", "u8", "u", "U", "L")


def is_sql_like(text: str) -> bool:
    if SQL_START.match(text) or SQL_STRONG.search(text):
        return True
    return bool(SQL_WEAK.search(text)) and bool(SQL_SYNTAX.search(text))


class Token:
    __slots__ = ("kind", "text", "line")

    def __init__(self, kind: str, text: str, line: int) -> None:
        self.kind = kind  # "code" | "str"
        self.text = text
        self.line = line


def tokenize(text: str) -> tuple[list[Token], list[tuple[int, str]]]:
    """Dzieli kod na fragmenty kodu i literaly napisowe. Zwraca (tokeny, komentarze[(wiersz, tresc)])."""
    tokens: list[Token] = []
    comments: list[tuple[int, str]] = []
    code: list[str] = []
    code_line = 1
    line = 1
    i, n = 0, len(text)

    def flush() -> None:
        nonlocal code, code_line
        if code:
            tokens.append(Token("code", "".join(code), code_line))
            code = []

    while i < n:
        c = text[i]
        two = text[i : i + 2]
        if two == "//":
            j = i
            while j < n and text[j] != "\n":
                j += 1
            comments.append((line, text[i:j]))
            i = j
        elif two == "/*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k, part in enumerate(text[i:j].split("\n")):
                comments.append((line + k, part))
            line += text.count("\n", i, j)
            code.append(" ")
            i = j
        elif c == "R" and text[i + 1 : i + 2] == '"' and _raw_prefix_ok(text, i):
            m = re.match(r'R"([^()\\ \t\n]{0,16})\(', text[i:])
            if not m:
                code.append(c)
                i += 1
                continue
            end_marker = ")" + m.group(1) + '"'
            start = i + m.end()
            j = text.find(end_marker, start)
            j = n if j < 0 else j
            flush()
            tokens.append(Token("str", text[start:j], line))
            line += text.count("\n", i, j + len(end_marker))
            i = min(n, j + len(end_marker))
            code_line = line
        elif c == '"':
            j = i + 1
            while j < n and text[j] != '"' and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            flush()
            tokens.append(Token("str", text[i + 1 : j], line))
            i = j + 1
            code_line = line
        elif c == "'" and not (i > 0 and (text[i - 1].isalnum() or text[i - 1] == "_")):
            j = i + 1
            while j < n and text[j] != "'" and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            code.append("''")
            i = j + 1
        else:
            if c == "\n":
                line += 1
            if not code:
                code_line = line
            code.append(c)
            i += 1
    flush()
    return tokens, comments


def _raw_prefix_ok(text: str, i: int) -> bool:
    """`R"` zaczyna surowy literal, gdy przed `R` jest granica albo dozwolony przedrostek (u8, u, U, L)."""
    j = i
    while j > 0 and (text[j - 1].isalnum() or text[j - 1] == "_"):
        j -= 1
    return text[j:i] in RAW_PREFIXES


def statements(tokens: list[Token]) -> list[tuple[int, int, list[Token]]]:
    """Grupuje tokeny w instrukcje konczone `;` (poza literalami). Zwraca (wiersz_start, wiersz_koniec, tokeny)."""
    out: list[tuple[int, int, list[Token]]] = []
    cur: list[Token] = []
    start = 1

    def close(end_line: int) -> None:
        nonlocal cur, start
        if cur:
            out.append((start, end_line, cur))
        cur = []

    for tok in tokens:
        if tok.kind == "str":
            if not cur:
                start = tok.line
            cur.append(tok)
            continue
        pieces = tok.text.split(";")
        line = tok.line
        for idx, piece in enumerate(pieces):
            if piece.strip() and not cur:
                lead = piece[: len(piece) - len(piece.lstrip())]
                start = line + lead.count("\n")
            if piece.strip():
                cur.append(Token("code", piece, line))
            line += piece.count("\n")
            if idx < len(pieces) - 1:
                close(line)
    close(tokens[-1].line if tokens else 1)
    return out


def sql_variable(toks: list[Token]) -> str | None:
    """Nazwa zmiennej, do ktorej instrukcja przypisuje pierwszy literal SQL (albo None)."""
    before = ""
    for t in toks:
        if t.kind == "str":
            if is_sql_like(t.text):
                before = before.rstrip()
                m = VAR_ASSIGN.search(before) or VAR_CTOR.search(before)
                return m.group(1) if m else None
            before += '"S"'
        else:
            before += t.text
    return None


def var_extended(var: str, code: str) -> bool:
    """Zmienna SQL uzyta jako operand `+`/`<<`, odbiorca `+=`/`.append()`..., albo argument format()/strcat()."""
    v = r"(?<![\w.])" + re.escape(var) + r"\b"
    patterns = (
        v + r"\s*(?:\+|<<)",  # q + x, q += x, q << x
        r"(?:\+|<<)\s*" + v,  # x + q
        v + r"\s*\.\s*(?:append|insert|replace|push_back)\s*\(",
        r"\b(?:format|vformat|format_to|sprintf|snprintf|strcat|strncat|wcscat)\s*\([^;]*" + v,
    )
    return any(re.search(p, code) for p in patterns)


def check_text(rel: str, text: str) -> list[str]:
    problems: list[str] = []
    tokens, comments = tokenize(text)
    allow_lines: set[int] = set()
    for l_no, body in comments:  # znacznik liczy sie tylko w komentarzu
        m = ALLOW_MARK.search(body)
        if m is None:
            continue
        if m.group(1).strip():
            allow_lines.add(l_no)
        else:
            problems.append(f"{rel}:{l_no}: sql-lint-allow bez powodu")

    # 3, 4: surowe API i skrypty wielu instrukcji.
    if rel not in SQLITE_API_ALLOW:
        for m in RAW_INCLUDE.finditer(text):
            problems.append(f"{rel}:{text.count(chr(10), 0, m.start()) + 1}: #include sqlite3.h poza opakowaniem")
    for tok in tokens:
        if tok.kind != "code":
            continue
        for m in RAW_SQLITE.finditer(tok.text):
            if rel not in SQLITE_API_ALLOW:
                ln = tok.line + tok.text.count("\n", 0, m.start())
                problems.append(f"{rel}:{ln}: surowe API SQLite ({m.group(0)}) poza opakowaniem sqlite.cpp")
        for m in DDL_USE.finditer(tok.text):
            if rel not in DDL_ALLOW:
                ln = tok.line + tok.text.count("\n", 0, m.start())
                problems.append(f"{rel}:{ln}: skrypty wielu instrukcji ({m.group(0).strip()}) tylko w migracjach")

    # 1, 1b, 2: skladanie SQL.
    stmts = statements(tokens)
    sql_vars: set[str] = set()
    for _, _, toks in stmts:
        name = sql_variable(toks)
        if name:
            sql_vars.add(name)

    for start, end, toks in stmts:
        if any(start <= ln <= end for ln in allow_lines):
            continue
        code = " ".join(t.text if t.kind == "code" else '"S"' for t in toks)
        sql_lits = [t for t in toks if t.kind == "str" and is_sql_like(t.text)]
        for t in sql_lits:
            if FORMAT_PLACEHOLDER.search(t.text):
                problems.append(f"{rel}:{t.line}: znacznik formatowania w literale SQL (uzyj parametrow ?N)")
        used = [v for v in sorted(sql_vars) if var_extended(v, code)]
        if (sql_lits and BUILD_OPERATOR.search(code)) or used:
            line = sql_lits[0].line if sql_lits else start
            why = "SQL skladany z lancuchow" if sql_lits else f"zmienna SQL ({used[0]}) rozbudowywana w czasie dzialania"
            problems.append(f"{rel}:{line}: {why} (uzyj Statement::bind_*): {' '.join(code.split())[:100]}")
    return problems


def is_scanned(parts: tuple[str, ...]) -> bool:
    """Pomija tylko `tests` bezposrednio pod celem (server/<cel>/tests, libs/<lib>/tests)."""
    return not (len(parts) >= 3 and parts[2] == "tests")


def run(root: Path) -> int:
    problems: list[str] = []
    files = 0
    for d in SCAN_DIRS:
        base = root / d
        if not base.is_dir():
            continue
        for p in sorted(base.rglob("*")):
            rel_parts = p.relative_to(root).parts
            if not p.is_file() or p.suffix not in EXTENSIONS or not is_scanned(rel_parts):
                continue
            files += 1
            problems += check_text(p.relative_to(root).as_posix(), p.read_text(encoding="utf-8"))
    stale = [k for k in {**SQLITE_API_ALLOW, **DDL_ALLOW} if not (root / k).exists()]
    problems += [f"ALLOW: nieistniejacy plik {k}" for k in stale]
    if problems:
        print(f"Lint R3-17: {len(problems)} problem(ow):", file=sys.stderr)
        for pr in problems:
            print("  - " + pr, file=sys.stderr)
        return 1
    print(f"OK: {files} plik(ow) w server/ i libs/ bez skladania SQL z lancuchow")
    return 0


def selftest() -> int:
    bad = {
        "konkatenacja": 'void f(){ std::string q = "SELECT * FROM t WHERE id = " + id; }',
        "konkatenacja z prawej": 'auto q = name + " FROM t WHERE x";',
        "plus-rowna sie": 'void f(){ std::string q = "UPDATE t SET a = 1"; q += " WHERE id = 1"; }',
        "format": 'auto q = std::format("INSERT INTO t VALUES({})", v);',
        "sprintf": 'void f(){ snprintf(buf, 9, "DELETE FROM t WHERE id=%d", id); }',
        "placeholder %s": 'constexpr auto kQ = "SELECT %s FROM t";',
        "placeholder {}": 'constexpr auto kQ = "SELECT {} FROM t";',
        "strumien": 'void f(){ std::ostringstream o; o << "SELECT " << col << " FROM t"; }',
        "append": 'void f(){ q.append("WHERE x = 1"); q.append("SELECT 1"); }',
        "surowe API": 'void f(){ sqlite3_exec(db, "x", nullptr, nullptr, nullptr); }',
        "include sqlite": "#include <sqlite3.h>\nint x;",
        "include sqlite w cudzyslowie": '#include "sqlite3.h"\nint x;',
        "skrypt DDL": 'void f(){ db.exec_script("CREATE TABLE a(x)"); }',
        "DdlAccess": "void f(){ DdlAccess::run(db, s); }",
        "allow bez powodu": 'auto q = "SELECT 1 FROM t" + x; // sql-lint-allow:',
        "literal w nastepnym wierszu": 'auto q =\n    "SELECT * FROM t WHERE a = "\n    + x;',
        "surowy literal": 'auto q = R"sql(SELECT * FROM t WHERE a = )sql" + x;',
        "surowy u8R": 'auto q = u8R"(SELECT * FROM t WHERE a = )" + x;',
        "append w nastepnej instrukcji": 'void f(){ std::string q = "SELECT * FROM t WHERE id = "; q.append(id); }',
        "plus-rowna w nastepnej": 'void f(){ std::string q = "SELECT 1 FROM t WHERE a=";\n q += id; }',
        "male litery": 'void f(){ q += " where id=" + id; }',
        "slabe slowo ze skladnia": 'auto q = " and id=" + id;',
        "allow w literale": 'auto q = "SELECT * FROM t WHERE a = " + x + " sql-lint-allow: x";',
    }
    good = {
        "stala": 'constexpr auto kQ = "SELECT a FROM t WHERE id = ?1";',
        "prepare": 'auto s = db.prepare("INSERT INTO t(a, b) VALUES(?1, ?2)");',
        "sklejone literaly": 'auto s = db.prepare("SELECT a "\n                    "FROM t WHERE id = ?1");',
        "arytmetyka bez SQL": "int f(int a){ return a + 1; }",
        "inkrementacja": 'void f(){ ++i; i++; auto s = db.prepare("SELECT 1"); }',
        "tekst nie-SQL": 'auto m = "Brak pliku " + name;',
        "tekst z slabym slowem": 'auto m = "Dane w pliku " + name;',
        "komentarz": '// "SELECT * FROM t" + x\nint a;',
        "blokowy komentarz": '/* q = "SELECT * FROM t WHERE a" + x; */ int a;',
        "allow z powodem": 'auto q = "PRAGMA user_version = " + n;  // sql-lint-allow: numer z kodu, nie dane',
        "separator cyfr": "int x = 1'000 + 2;",
        "surowy bez operatora": 'constexpr auto kS = R"sql(\nCREATE TABLE a(x INTEGER);\nCREATE TABLE b(y TEXT);\n)sql";',
        "log": 'void f(){ log("Brak tabeli SELECT w logu"); }',
        "zmienna SQL uzyta bez skladania": 'void f(){ constexpr auto kQ = "SELECT 1 FROM t"; db.prepare(kQ); }',
    }
    failures = []
    for name, src in bad.items():
        if not check_text("server/x/src/a.cpp", src):
            failures.append(f"powinno byc zgloszone: {name}")
    for name, src in good.items():
        found = check_text("server/x/src/a.cpp", src)
        if found:
            failures.append(f"nie powinno byc zgloszone: {name}: {found}")
    # Wyjatki plikowe.
    if check_text("server/infra/src/sqlite.cpp", "#include <sqlite3.h>\nvoid f(){ sqlite3_exec(a,b,c,d,e); }"):
        failures.append("sqlite.cpp powinien moc uzywac sqlite3_*")
    if check_text("server/infra/src/migrations.cpp", "void f(){ DdlAccess::run(db, s); }"):
        failures.append("migrations.cpp powinien moc uzywac DdlAccess")
    if not check_text("server/http/src/a.cpp", "void f(){ DdlAccess::run(db, s); }"):
        failures.append("poza migracjami DdlAccess powinien byc zgloszony")
    if not is_scanned(("server", "http", "src", "tests", "x.cpp")) or is_scanned(("server", "http", "tests", "x.cpp")):
        failures.append("is_scanned: tests pod celem pomijane, glebiej skanowane")
    if failures:
        print("selftest: NIEZALICZONE:\n  - " + "\n  - ".join(failures), file=sys.stderr)
        return 1
    print("selftest OK")
    return 0


if __name__ == "__main__":
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest":
        sys.exit(selftest())
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        sys.exit(2)
    sys.exit(run(Path(sys.argv[1])))
