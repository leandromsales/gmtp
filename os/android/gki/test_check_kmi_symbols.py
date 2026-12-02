#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Offline regression tests for check_kmi_symbols.py (run: python3 test_check_kmi_symbols.py).

The fixture reproduces the layout of a real ACK partner list (the android16-6.12
`xiaomi` list has 195 unindented entries): indented entries, unindented
entries, trailing whitespace, comments, a second section and a section that
Kleaf ignores. Issue: PR #128 review finding 1.
"""
import unittest

import check_kmi_symbols as c

FIXTURE = """\
# commit comment
[abi_symbol_list]
  indented_one
  indented_two   
# a comment between entries
  after_comment
unindented_one
unindented_two\t

[other_whitelist]
 second_section
[not_a_list]
  ignored_symbol
"""


class ParserTest(unittest.TestCase):
    def test_kleaf_semantics(self):
        got = c.parse_symbol_list(FIXTURE)
        for s in ("indented_one", "indented_two", "unindented_one", "unindented_two",
                  "after_comment", "second_section"):
            self.assertIn(s, got)
        self.assertNotIn("ignored_symbol", got)
        self.assertNotIn("# a comment between entries", got)

    def test_simple_parser_agrees(self):
        self.assertEqual(c.parse_symbol_list(FIXTURE), c.parse_symbol_list_simple(FIXTURE))

    def test_old_two_space_match_would_miss_entries(self):
        two_space = {l[2:].rstrip() for l in FIXTURE.splitlines() if l.startswith("  ")}
        self.assertNotIn("unindented_one", two_space)  # the bug fixed in this PR
        self.assertIn("unindented_one", c.parse_symbol_list(FIXTURE))


    def test_mixed_indentation_falls_back(self):
        text = "[abi_symbol_list]\nfirst\n  indented_after_plain\n"
        self.assertEqual(c.parse_symbol_list(text), {"first", "indented_after_plain"})


class ExportTest(unittest.TestCase):
    def test_classification(self):
        self.assertEqual(c.classify_export(None), "not exported")
        self.assertEqual(c.classify_export({"EXPORT_SYMBOL"}), "exported")
        self.assertEqual(c.classify_export({"EXPORT_SYMBOL_GPL"}), "exported (GPL only)")
        self.assertEqual(c.classify_export({"EXPORT_IPV6_MOD"}), "exported only by EXPORT_IPV6_MOD")
        self.assertEqual(c.classify_export({"EXPORT_IPV6_MOD", "EXPORT_SYMBOL"}), "exported")

    def test_export_regex(self):
        self.assertEqual(c.EXPORT_RE.search("EXPORT_SYMBOL_GPL(inet_csk_get_port);").group(1), "inet_csk_get_port")
        self.assertEqual(c.EXPORT_RE.search("EXPORT_IPV6_MOD(inet_hash_connect);").group(1), "inet_hash_connect")

    def test_required_list_has_no_comment_only_symbols(self):
        syms = c.read_required(c.os.path.join(c.os.path.dirname(c.os.path.abspath(__file__)), "kmi-required-symbols.txt"))
        for s in ("crypto_shash_init", "sg_init_one", "inet_protos"):
            self.assertNotIn(s, syms)
        self.assertEqual(len(syms), len(set(syms)))


class UsageErrorTest(unittest.TestCase):
    def test_missing_symbols_file_exits_2(self):
        rc = c.main(["--symbols", "/nonexistent-gmtp-kmi-list", "android16-6.12@deadbeef"])
        self.assertEqual(rc, 2)


if __name__ == "__main__":
    unittest.main()
