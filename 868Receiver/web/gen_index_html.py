#!/usr/bin/env python3
"""Generates 868Receiver/src/generated/index_html.h from 868Receiver/web/index.html.

The header holds the web portal page as the PROGMEM raw string literal INDEX_HTML that
src/web_portal.cpp sends. The page is stored unchanged in index.html; the header is a build
product (git-ignored) and is regenerated

  * by PlatformIO before every build (extra_scripts = pre:web/gen_index_html.py, both envs),
  * by .github/scripts/run_cppcheck.sh (cppcheck does not run PlatformIO),
  * by tests/test_portal_html.py (byte-identity check).

Stdlib only. Run by hand: python 868Receiver/web/gen_index_html.py
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else None
DELIM = "rawliteral"


def generate(html_bytes):
    """Returns the header text for the page content (bytes of index.html).

    The raw literal starts right after '(' with a newline and ends with the last byte of
    index.html (its trailing newline), exactly as the page was embedded in web_portal.cpp.
    CRLF is folded to LF, as the compiler does inside a raw string literal, so a Windows
    checkout with autocrlf serves the same bytes.
    """
    html = html_bytes.decode("utf-8").replace("\r\n", "\n")
    if ")" + DELIM + '"' in html:
        raise ValueError("index.html contains the raw string terminator )%s\"" % DELIM)
    return ("// Generated from web/index.html by web/gen_index_html.py. Do not edit, do not commit.\n"
            "#pragma once\n"
            "\n"
            "static const char INDEX_HTML[] PROGMEM = R\"" + DELIM + "(\n" + html + ")" + DELIM + "\";\n")


def build(web_dir):
    """Writes ../src/generated/index_html.h next to web_dir if the content changed."""
    src = os.path.join(web_dir, "index.html")
    out_dir = os.path.join(os.path.dirname(web_dir), "src", "generated")
    out = os.path.join(out_dir, "index_html.h")
    with open(src, "rb") as f:
        text = generate(f.read())
    os.makedirs(out_dir, exist_ok=True)
    try:
        with open(out, "r", encoding="utf-8", newline="") as f:
            if f.read() == text:
                return out            # unchanged: keep the timestamp, no needless rebuild
    except FileNotFoundError:
        pass
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return out


if "Import" in globals():              # run by PlatformIO (SCons) as a pre: extra script
    Import("env")                      # noqa: F821 (provided by SCons)
    build(os.path.join(env.subst("$PROJECT_DIR"), "web"))  # noqa: F821
elif __name__ == "__main__":
    print(build(HERE))
