#!/usr/bin/env python3
"""Testy check_routes.py poza jego --selftest: kazda roznica miedzy routes.hpp a openapi.yaml musi byc
zgloszona, niepoprawne wejscia to Failure, znane luki oznaczone expectedFailure.

Uzycie: python -I test_check_routes.py
"""
from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("check_routes", HERE / "check_routes.py")
cr = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cr)

HDR = cr._HDR
YAML = cr._YAML


def problems(header: str = HDR, yaml: str = YAML) -> list:
    return cr.compare(cr.parse_header(header), cr.parse_openapi(yaml))


class Mismatches(unittest.TestCase):
    def test_baseline_is_consistent(self) -> None:
        self.assertEqual(problems(), [])

    def test_each_field_mismatch_is_reported(self) -> None:
        cases = {
            "metoda": ("delete:\n      operationId: dropDev", "put:\n      operationId: dropDev", "metoda"),
            "auth": ("{auth: bearer, role: admin", "{auth: none, role: admin", "auth"),
            "rola": ("role: admin", "role: any", "rola"),
            "siec": ("network: private", "network: any", "siec"),
            "limit": ("x-es-max-body: 256", "x-es-max-body: 255", "limit tresci"),
            "sciezka": ("/devices/{id}:", "/devices/{ident}:", "sciezka"),
        }
        for name, (old, new, label) in cases.items():
            with self.subTest(name):
                self.assertIn(old, YAML)
                try:
                    found = problems(yaml=YAML.replace(old, new))
                except cr.Failure:
                    found = ["Failure"]  # niespojnosc security/auth tez jest wykryciem
                self.assertTrue(found)
                if found != ["Failure"]:
                    self.assertTrue(any(label in p for p in found), found)

    def test_default_limit_get_is_0_and_explicit_0_is_equal(self) -> None:
        explicit = YAML.replace("      security: []\n", "      security: []\n      x-es-max-body: 0\n")
        self.assertEqual(problems(yaml=explicit), [])

    def test_default_limit_depends_on_method(self) -> None:
        # POST bez x-es-max-body ma 65536, DELETE bez niego 0.
        post = cr.parse_openapi(YAML.replace("  /info:\n    get:", "  /info:\n    post:"))
        self.assertEqual(post["getInfo"][6], 65536)
        no_limit = cr.parse_openapi(YAML.replace("      x-es-max-body: 256\n", ""))
        self.assertEqual(no_limit["dropDev"][6], 0)

    def test_operation_only_on_one_side(self) -> None:
        extra = YAML.replace(
            "components:",
            "  /extra:\n    get:\n      operationId: extraOp\n      x-es-requires: {auth: bearer}\ncomponents:",
        )
        self.assertTrue(any("brak w routes.hpp" in p for p in problems(yaml=extra)))
        longer = HDR + '\n#undef X\n'
        self.assertEqual(problems(header=longer), [])

    def test_admin_paths_are_rejected_on_both_sides(self) -> None:
        for path in ("/admin", "/admin/users"):
            with self.subTest(path):
                self.assertTrue(any("/admin/*" in p for p in problems(yaml=YAML.replace("/devices/{id}:", path + ":"))))
                self.assertTrue(
                    any("/admin/*" in p for p in problems(header=HDR.replace("/devices/{id}", path)))
                )
        # prefiks bez ukosnika to nie /admin
        self.assertFalse(any("/admin/*" in p for p in problems(yaml=YAML.replace("/devices/{id}:", "/administrators:"))))

    def test_duplicate_method_and_path_is_reported(self) -> None:
        hdr = HDR.replace("R(dropDev, delete_, \"/devices/{id}\"", "R(dropDev, get, \"/info\"")
        self.assertTrue(any("dwa razy" in p for p in problems(header=hdr)))


class InputValidation(unittest.TestCase):
    def test_header_rejects_unknown_tokens(self) -> None:
        for old, new in (
            ("any_role", "everyone"),
            ("any_network", "everywhere"),
            ("bearer", "basic"),
            (" get,", " fetch,"),
        ):
            with self.subTest(new):
                with self.assertRaises(cr.Failure):
                    cr.parse_header(HDR.replace(old, new, 1))

    def test_header_rejects_duplicate_operation_id(self) -> None:
        with self.assertRaises(cr.Failure):
            cr.parse_header(HDR.replace("dropDev", "getInfo"))

    def test_header_rejects_garbage_between_entries(self) -> None:
        with self.assertRaises(cr.Failure):
            cr.parse_header(HDR.replace("\n    R(dropDev", "\n    garbage R(dropDev"))

    def test_header_without_macro_or_without_entries(self) -> None:
        for text in ("", "#define OTHER(R) R(x)\n", "#define ES_ROUTES(R)\n"):
            with self.subTest(text):
                with self.assertRaises(cr.Failure):
                    cr.parse_header(text)

    def test_header_block_comment_inside_list_is_rejected_not_ignored(self) -> None:
        with self.assertRaises(cr.Failure):
            cr.parse_header(HDR.replace("    R(dropDev", "    /* nic */ R(dropDev"))

    def test_openapi_rejects_missing_pieces(self) -> None:
        for name, yaml in {
            "brak paths": "components:\n  schemas: {}\n",
            "brak x-es-requires": YAML.replace("      x-es-requires: {auth: none}\n", ""),
            "brak operationId": YAML.replace("      operationId: dropDev\n", ""),
            "zla rola": YAML.replace("role: admin", "role: root"),
            "nieznany klucz": YAML.replace("network: private}", "network: private, zone: x}"),
            "duplikat operationId": YAML.replace("operationId: dropDev", "operationId: getInfo"),
            "security niezgodne z auth": YAML.replace("      security: []\n", ""),
        }.items():
            with self.subTest(name):
                with self.assertRaises(cr.Failure):
                    cr.parse_openapi(yaml)

    def test_patch_operation_without_table_row_is_reported(self) -> None:
        yaml = YAML.replace(
            "  /info:\n    get:",
            "  /info:\n    patch:\n      operationId: patchInfo\n      security: []\n"
            "      x-es-requires: {auth: none}\n    get:",
        )
        self.assertTrue(any("patchInfo" in p for p in problems(yaml=yaml)))


class KnownGaps(unittest.TestCase):
    @unittest.expectedFailure
    def test_head_options_trace_operations_are_not_ignored(self) -> None:
        yaml = YAML.replace(
            "  /info:\n    get:",
            "  /info:\n    head:\n      operationId: headInfo\n      security: []\n"
            "      x-es-requires: {auth: none}\n    get:",
        )
        self.assertTrue(any("headInfo" in p for p in problems(yaml=yaml)))


if __name__ == "__main__":
    unittest.main(verbosity=1)
