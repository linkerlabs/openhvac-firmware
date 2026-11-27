"""Unit tests for toolchain/pack_portal.py (captive portal HTML/CSS/JS minifier and packer)."""

import gzip
import re
import unittest

from toolchain.pack_portal import (
    HTML_SRC,
    minify_html,
)

FIXTURE = """<!DOCTYPE html>
<html>
<head>
  <style>
    /* css comment */
    .a { color: red; }   .b :hover { margin: 0 }
    .c::after { content: "// not a comment /* nor this */"; }
  </style>
</head>
<body>
  <!-- markup comment -->
  <a href="https://example.com/a//b">link</a>
  <svg xmlns="http://www.w3.org/2000/svg"></svg>
  <script>
    // line comment
    const url = "http://host//path";   // trailing comment
    const marker = '<!-- keep me -->';
    const tpl = `a  //  b ${1 + 1}   <!-- tpl -->`;
    /* block */ const slash = "a\\\\//b";
    const esc = 'it\\'s // fine';
    fetch("/wifisave", { method: "POST" });
  </script>
</body>
</html>
"""


class TestMinifyHtml(unittest.TestCase):
    def setUp(self):
        self.out = minify_html(FIXTURE)

    def test_js_string_literals_survive(self):
        self.assertIn('"http://host//path"', self.out)
        self.assertIn("'<!-- keep me -->'", self.out)
        self.assertIn("`a  //  b ${1 + 1}   <!-- tpl -->`", self.out)
        self.assertIn("'it\\'s // fine'", self.out)
        self.assertIn('"a\\\\//b"', self.out)

    def test_urls_survive(self):
        self.assertIn("https://example.com/a//b", self.out)
        self.assertIn("http://www.w3.org/2000/svg", self.out)

    def test_css_string_survives_and_comment_removed(self):
        self.assertIn('"// not a comment /* nor this */"', self.out)
        self.assertNotIn("css comment", self.out)
        # Descendant selector must not turn into a pseudo-class on the element itself
        self.assertIn(".b :hover", self.out)

    def test_comments_removed(self):
        self.assertNotIn("line comment", self.out)
        self.assertNotIn("trailing comment", self.out)
        self.assertNotIn("block", self.out)
        self.assertNotIn("markup comment", self.out)

    def test_js_newlines_preserved_for_asi(self):
        # Statements without semicolons would merge if every newline became a space
        out = minify_html("<script>\nlet a = 1\nlet b = 2\n</script>")
        self.assertIn("let a = 1\nlet b = 2", out)

    def test_output_is_deterministic_and_smaller(self):
        self.assertEqual(self.out, minify_html(FIXTURE))
        self.assertLess(len(self.out), len(FIXTURE))

    def test_real_portal_roundtrip(self):
        """The shipped page keeps the POST form and its fetch target after minify + gzip."""
        raw = HTML_SRC.read_text(encoding="utf-8")
        mini = minify_html(raw)
        restored = gzip.decompress(gzip.compress(mini.encode("utf-8"), mtime=0)).decode("utf-8")
        self.assertEqual(restored, mini)
        self.assertRegex(mini, r'<form[^>]*action="/wifisave"[^>]*method="POST"')
        self.assertIsNone(re.search(r'method="GET"', mini))
        self.assertIn('fetch("/config.json")', mini)


if __name__ == "__main__":
    unittest.main()
