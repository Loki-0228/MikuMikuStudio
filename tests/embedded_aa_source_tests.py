"""Check the license and compiler input in the actual generated Windows headers."""
import re
import sys
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from embedded_aa_source import compact

HEADERS = Path(sys.argv.pop(1))


class EmbeddedAA(unittest.TestCase):
    def test_references(self):
        for name in ("fxaa", "smaa"):
            with self.subTest(name=name):
                path = ROOT / "third_party" / name / (name.upper() + ".hlsl")
                original = path.read_bytes().replace(b"\r\n", b"\n")
                header = (HEADERS / (name + "_reference.hpp")).read_bytes().replace(b"\r\n", b"\n")
                tag = name.encode("ascii")
                lines = re.findall(b'R"' + tag + rb'\((.*?)\)' + tag + b'"', header, re.S)
                embedded = b"".join(lines)
                self.assertEqual(embedded, compact(original, path.name))
                self.assertEqual(original.count(b"\n"), embedded.count(b"\n"))
                self.assertLess(len(embedded), len(original))
                end = original.index(b"*/") + 2 if name == "smaa" else original.index(b"/*")
                self.assertIn(b"copyright", original[:end].lower())
                self.assertEqual(embedded[:end], original[:end])
                # Neither vendor file uses comment delimiters in strings.
                # Compare executable lines separately to preserve line mappings.
                def code(source):
                    stripped = re.sub(rb"/\*.*?\*/|//[^\n]*", lambda m: b" " + b"\n" * m[0].count(b"\n"),
                                      source, flags=re.S)
                    return [line.strip() for line in stripped.split(b"\n")]
                self.assertEqual(code(original), code(embedded))

    def test_quoted_text_and_adjacent_tokens(self):
        head = b"/* Copyright example */\n"
        body = b'  "https://example.org/*text*/" // comment\n  int/**/x;\n'
        self.assertEqual(compact(head + body, "SMAA.hlsl"),
                         head + b'"https://example.org/*text*/"  \nint x;\n')

    def test_preserve_uncertain_input(self):
        for body in (b"// more license terms\n", b"// note \\\nfloat x;\n",
                     b"#define X a\\\n b\n", b"/* SPDX-License-Identifier: MIT */\n"):
            source = b"/* Copyright example */\n" + body
            self.assertEqual(compact(source, "SMAA.hlsl"), source)


if __name__ == "__main__":
    unittest.main()
