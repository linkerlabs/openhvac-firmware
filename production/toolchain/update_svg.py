#!/usr/bin/env python3
"""
OpenHVAC SVG Asset Synchronizer
--------------------------------
Automatically sanitizes, adapts, and injects updated SVG logos (header and footer)
into the production captive portal template and developer mockups, then re-packs
captive_index.h.

Uses 100% Python standard library.

Usage:
  python toolchain/update_svg.py
  python toolchain/update_svg.py --header assets/fulllogo.svg --footer assets/small_logo.svg
  python toolchain/update_svg.py --header path/to/new_logo.svg
"""

import argparse
import re
import sys
from pathlib import Path

_CURRENT = Path(__file__).resolve().parent.parent
REPO_ROOT = _CURRENT.parent if (_CURRENT.parent / "yaml").exists() else _CURRENT
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

DEFAULT_HEADER_SVG = REPO_ROOT / "assets" / "fulllogo.svg"
DEFAULT_FOOTER_SVG = REPO_ROOT / "assets" / "small_logo.svg"

TARGET_HTML_FILES = [
    REPO_ROOT / "components" / "captive_portal" / "web" / "index.html",
    REPO_ROOT / "docs" / "mockups" / "captive_portal_preview.html",
]

# Injection anchor regexes
HEADER_ANCHOR_RE = re.compile(
    r"(<!--\s*LINKERLABS_HEADER_LOGO_START\s*-->)(.*?)(<!--\s*LINKERLABS_HEADER_LOGO_END\s*-->)",
    flags=re.DOTALL,
)

FOOTER_ANCHOR_RE = re.compile(
    r"(<!--\s*LINKERLABS_FOOTER_ICON_START\s*-->)(.*?)(<!--\s*LINKERLABS_FOOTER_ICON_END\s*-->)",
    flags=re.DOTALL,
)


def sanitize_svg(raw_svg: str, is_footer: bool = False) -> str:
    """Cleans up SVG, strips XML headers, and makes fills theme-adaptive."""
    svg = raw_svg.strip()

    # Strip XML declaration and doctype
    svg = re.sub(r"<\?xml.*?\?>", "", svg, flags=re.DOTALL)
    svg = re.sub(r"<!DOCTYPE.*?>", "", svg, flags=re.DOTALL)
    svg = re.sub(r"<!--.*?-->", "", svg, flags=re.DOTALL)
    svg = re.sub(r"<title>.*?</title>", "", svg, flags=re.DOTALL)

    # Extract the <svg ...>...</svg> block
    match = re.search(r"<svg.*?</svg>", svg, flags=re.DOTALL)
    if not match:
        raise ValueError("Could not find a valid <svg> element in input.")
    svg = match.group(0).strip()

    if is_footer:
        # Ensure class="footer-icon"
        if 'class="footer-icon"' not in svg:
            svg = re.sub(r"<svg\b", '<svg class="footer-icon"', svg, count=1)

        # In footer icon, make left link adapt to link color (currentColor)
        # and preserve cyan/sky-blue for the right polygon
        svg = re.sub(r'fill="#ffffff"|fill="white"', 'fill="currentColor"', svg, flags=re.IGNORECASE)
        # Also handle Illustrator class fills if present
        svg = re.sub(r'\.cls-1\{fill:#ffffff\}', '.cls-1{fill:currentColor}', svg, flags=re.IGNORECASE)
    else:
        # In header logo, adapt text and primary link to theme variables
        svg = re.sub(r'fill="#ffffff"|fill="white"', 'fill="var(--text-main)"', svg, flags=re.IGNORECASE)
        svg = re.sub(r'fill="#b3b3b3"', 'fill="var(--text-muted)"', svg, flags=re.IGNORECASE)
        svg = re.sub(r'\.cls-1\{fill:#ffffff\}', '.cls-1{fill:var(--text-main)}', svg, flags=re.IGNORECASE)
        svg = re.sub(r'\.cls-3\{fill:#ffffff\}', '.cls-3{fill:var(--text-main)}', svg, flags=re.IGNORECASE)
        svg = re.sub(r'\.cls-2\{fill:#b3b3b3\}', '.cls-2{fill:var(--text-muted)}', svg, flags=re.IGNORECASE)

    # Standardize indentation
    lines = [f"        {line.strip()}" for line in svg.splitlines() if line.strip()]
    return "\n" + "\n".join(lines) + "\n        "


def update_svg_in_html(
    html_path: Path,
    header_svg_clean: str | None,
    footer_svg_clean: str | None,
) -> bool:
    if not html_path.exists():
        print(f"[WARN] Target file does not exist: {html_path.relative_to(REPO_ROOT)}")
        return False

    content = html_path.read_text(encoding="utf-8")
    modified = False

    if header_svg_clean:
        if HEADER_ANCHOR_RE.search(content):
            content = HEADER_ANCHOR_RE.sub(
                rf"\1{header_svg_clean}\3",
                content,
            )
            modified = True
        else:
            print(f"[WARN] Header anchor not found in {html_path.relative_to(REPO_ROOT)}")

    if footer_svg_clean:
        if FOOTER_ANCHOR_RE.search(content):
            content = FOOTER_ANCHOR_RE.sub(
                rf"\1{footer_svg_clean}\3",
                content,
            )
            modified = True
        else:
            print(f"[WARN] Footer anchor not found in {html_path.relative_to(REPO_ROOT)}")

    if modified:
        html_path.write_text(content, encoding="utf-8")
    return modified


def main() -> int:
    parser = argparse.ArgumentParser(
        description="OpenHVAC SVG Asset Synchronizer",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "--header",
        type=Path,
        default=DEFAULT_HEADER_SVG,
        help=f"Path to header SVG (default: {DEFAULT_HEADER_SVG.relative_to(REPO_ROOT)})",
    )
    parser.add_argument(
        "--footer",
        type=Path,
        default=DEFAULT_FOOTER_SVG,
        help=f"Path to footer icon SVG (default: {DEFAULT_FOOTER_SVG.relative_to(REPO_ROOT)})",
    )
    parser.add_argument(
        "--no-pack",
        action="store_true",
        help="Skip calling toolchain/pack_portal.py after updating HTML files",
    )

    args = parser.parse_args()

    header_clean = None
    footer_clean = None

    print("=" * 65)
    print("OpenHVAC SVG Asset Synchronizer")
    print("=" * 65)

    if args.header and args.header.exists():
        print(f"• Loading Header SVG : {args.header.relative_to(REPO_ROOT)} ({args.header.stat().st_size:,} bytes)")
        header_raw = args.header.read_text(encoding="utf-8")
        header_clean = sanitize_svg(header_raw, is_footer=False)
    elif args.header:
        print(f"[ERROR] Header SVG not found: {args.header}")
        return 1

    if args.footer and args.footer.exists():
        print(f"• Loading Footer SVG : {args.footer.relative_to(REPO_ROOT)} ({args.footer.stat().st_size:,} bytes)")
        footer_raw = args.footer.read_text(encoding="utf-8")
        footer_clean = sanitize_svg(footer_raw, is_footer=True)
    elif args.footer:
        print(f"[ERROR] Footer SVG not found: {args.footer}")
        return 1

    updated_count = 0
    for target in TARGET_HTML_FILES:
        if update_svg_in_html(target, header_clean, footer_clean):
            print(f"[OK] Injected SVG assets into: {target.relative_to(REPO_ROOT)}")
            updated_count += 1

    if not args.no_pack and updated_count > 0:
        print("\nRe-packing C++ captive_index.h header...")
        from toolchain.pack_portal import pack_portal
        raw_sz, mini_sz, gz_sz = pack_portal()
        print(f"[SUCCESS] captive_index.h rebuilt! (Gzip: {gz_sz:,} bytes / {gz_sz / 1024:.2f} KB)")

    print("=" * 65)
    print("SVG synchronization complete!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
