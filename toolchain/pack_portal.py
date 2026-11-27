"""
OpenHVAC Captive Portal Packer
Minifies and gzip-compresses components/captive_portal/web/index.html
into the C++ PROGMEM header components/captive_portal/captive_index.h.
Uses 100% Python standard library.
"""

import gzip
import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
HTML_SRC = REPO_ROOT / "components" / "captive_portal" / "web" / "index.html"
HEADER_OUT = REPO_ROOT / "components" / "captive_portal" / "captive_index.h"


_SCRIPT_STYLE_RE = re.compile(
    r"(<script\b[^>]*>)(.*?)(</script\s*>)|(<style\b[^>]*>)(.*?)(</style\s*>)",
    re.DOTALL | re.IGNORECASE,
)
_CSS_TIGHT_BEFORE = "{};,"  # no space needed before these
_CSS_TIGHT_AFTER = "{};,:"  # no space needed after these


def _minify_code(src: str, *, is_css: bool) -> str:
    """Strip comments and collapse whitespace in a JS or CSS block without touching string literals.

    A small state machine instead of regexes, so a "//" or "<!--" inside a quoted string (or a template literal)
    is data, not a comment. JS newlines are kept (collapsed to one) so automatic semicolon insertion keeps working.
    JS regex literals are not recognised; the portal source does not use them.
    """
    out: list[str] = []
    i = 0
    n = len(src)
    pending = ""  # "", " " or "\n": whitespace seen since the last emitted token

    def emit(chunk: str) -> None:
        nonlocal pending
        if pending and out:
            prev = out[-1][-1]
            nxt = chunk[0]
            if is_css:
                if prev not in _CSS_TIGHT_AFTER and nxt not in _CSS_TIGHT_BEFORE:
                    out.append(" ")
            else:
                out.append(pending)
        pending = ""
        out.append(chunk)

    def read_string(pos: int, quote: str) -> int:
        """Return the index just past the closing quote of a ' or " string starting at pos."""
        pos += 1
        while pos < n:
            c = src[pos]
            if c == "\\":
                pos += 2
                continue
            if c == quote or (c == "\n" and quote != "`"):
                return pos + 1
            pos += 1
        return n

    while i < n:
        c = src[i]
        two = src[i : i + 2]
        if c in " \t\r\n\f":
            if c == "\n" and not is_css:
                pending = "\n"
            elif pending != "\n":
                pending = " "
            i += 1
        elif two == "/*":
            j = src.find("*/", i + 2)
            i = n if j < 0 else j + 2
            if pending == "":
                pending = " "
        elif two == "//" and not is_css:
            j = src.find("\n", i)
            i = n if j < 0 else j  # keep the newline itself
        elif c in "'\"" or (c == "`" and not is_css):
            if c == "`":
                # Template literal: copy verbatim up to the closing backtick, honouring escapes and ${...} nesting
                j = i + 1
                depth = 0
                while j < n:
                    d = src[j]
                    if d == "\\":
                        j += 2
                        continue
                    if depth == 0 and d == "`":
                        j += 1
                        break
                    if d == "$" and src[j + 1 : j + 2] == "{":
                        depth += 1
                        j += 2
                        continue
                    if depth > 0 and d == "{":
                        depth += 1
                    elif depth > 0 and d == "}":
                        depth -= 1
                    j += 1
                emit(src[i:j])
                i = j
            else:
                j = read_string(i, c)
                emit(src[i:j])
                i = j
        else:
            emit(c)
            i += 1
    return "".join(out).strip()


def minify_html(html: str) -> str:
    """Lightweight deterministic HTML/CSS/JS minifier (stdlib only).

    HTML comments are removed from markup only. <script> and <style> bodies go through _minify_code(), which
    understands string literals, so "//", "/*" or "<!--" inside a JS string or a URL survive intact.
    """
    parts: list[str] = []
    pos = 0
    for m in _SCRIPT_STYLE_RE.finditer(html):
        parts.append(_minify_markup(html[pos : m.start()]))
        if m.group(1):
            parts.append(m.group(1) + _minify_code(m.group(2), is_css=False) + m.group(3))
        else:
            parts.append(m.group(4) + _minify_code(m.group(5), is_css=True) + m.group(6))
        pos = m.end()
    parts.append(_minify_markup(html[pos:]))
    return "".join(parts).strip()


def _minify_markup(markup: str) -> str:
    # Strip HTML comments (preserving conditional comments if any)
    content = re.sub(r"<!--(?!\[if).*?-->", "", markup, flags=re.DOTALL)
    content = re.sub(r"\s+", " ", content)
    content = re.sub(r">\s+<", "><", content)
    return content


def pack_portal() -> tuple[int, int, int]:
    if not HTML_SRC.exists():
        raise FileNotFoundError(f"Source portal HTML not found: {HTML_SRC}")

    raw_text = HTML_SRC.read_text(encoding="utf-8")
    raw_size = len(raw_text.encode("utf-8"))

    minified_text = minify_html(raw_text)
    minified_bytes = minified_text.encode("utf-8")
    minified_size = len(minified_bytes)

    # Compress with max compression level (9). mtime=0 keeps the gzip header free of the current time so an
    # unchanged index.html always yields a byte-identical header.
    gzipped_bytes = gzip.compress(minified_bytes, compresslevel=9, mtime=0)
    gz_size = len(gzipped_bytes)

    # Format into C++ header
    hex_lines = []
    line_bytes = []
    for i, b in enumerate(gzipped_bytes):
        line_bytes.append(f"0x{b:02x}")
        if len(line_bytes) == 16:
            hex_lines.append("    " + ", ".join(line_bytes) + ",")
            line_bytes = []
    if line_bytes:
        hex_lines.append("    " + ", ".join(line_bytes))

    hex_array_str = "\n".join(hex_lines)

    header_content = f"""#pragma once
// ==============================================================================
// OpenHVAC Custom Captive Portal - Auto-generated from web/index.html
// Raw: {raw_size:,} bytes | Minified: {minified_size:,} bytes | Gzip: {gz_size:,} bytes
// DO NOT EDIT DIRECTLY. Edit web/index.html and run: python toolchain/pack_portal.py
// ==============================================================================

#include "esphome/core/hal.h"

namespace esphome::captive_portal {{

constexpr uint8_t INDEX_GZ[] PROGMEM = {{
{hex_array_str}
}};

}}  // namespace esphome::captive_portal
"""

    # Write bytes with LF endings regardless of host OS (write_text would emit CRLF on Windows)
    HEADER_OUT.write_bytes(header_content.encode("utf-8"))
    return raw_size, minified_size, gz_size


if __name__ == "__main__":
    raw, mini, gz = pack_portal()
    print("=" * 60)
    print("OpenHVAC Captive Portal Asset Packer")
    print(f"  Source       : {HTML_SRC.relative_to(REPO_ROOT)}")
    print(f"  Output       : {HEADER_OUT.relative_to(REPO_ROOT)}")
    print(f"  Raw HTML     : {raw:,} bytes ({raw / 1024:.2f} KB)")
    print(f"  Minified     : {mini:,} bytes ({mini / 1024:.2f} KB)")
    print(f"  PROGMEM Gzip : {gz:,} bytes ({gz / 1024:.2f} KB)")
    print("Successfully generated captive_index.h!")
    print("=" * 60)
