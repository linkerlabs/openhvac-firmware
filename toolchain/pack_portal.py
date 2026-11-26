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


def minify_html(html: str) -> str:
    """Lightweight deterministic HTML/CSS/JS minifier."""
    # Strip HTML comments (preserving conditional comments if any)
    content = re.sub(r"<!--(?!\[if).*?-->", "", html, flags=re.DOTALL)

    # Strip CSS comments /* ... */
    content = re.sub(r"/\*.*?\*/", "", content, flags=re.DOTALL)

    # Strip single-line JS comments (careful with URLs like http://)
    content = re.sub(r"(?<!:)\/\/(?![^\r\n]*['\"]).*$", "", content, flags=re.MULTILINE)

    # Collapse whitespace outside of tags
    content = re.sub(r"\s+", " ", content)
    content = re.sub(r">\s+<", "><", content)
    content = re.sub(r"\s*([{}:;,=])\s*", r"\1", content)

    return content.strip()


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
