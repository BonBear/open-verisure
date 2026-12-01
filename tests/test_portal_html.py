"""The web portal page: web/index.html -> generated src/generated/index_html.h (INDEX_HTML).

The page must reach the browser byte for byte as it is in index.html, behind the same
R"rawliteral(...)rawliteral" PROGMEM symbol web_portal.cpp always used.
"""
import importlib.util
import os
import re

from conftest import ROOT

WEB = os.path.join(ROOT, "868Receiver", "web")


def _gen():
    spec = importlib.util.spec_from_file_location("gen_index_html", os.path.join(WEB, "gen_index_html.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _literal(header):
    m = re.search(r'static const char INDEX_HTML\[\] PROGMEM = R"rawliteral\((.*)\)rawliteral";\n\Z', header, re.DOTALL)
    assert m, "INDEX_HTML declaration not found"
    return m.group(1)


def test_header_reproduces_page_exactly(tmp_path):
    gen = _gen()
    with open(os.path.join(WEB, "index.html"), "rb") as f:
        raw = f.read()
    # the raw literal starts with a newline after '(' and ends with the file's last byte
    assert _literal(gen.generate(raw)).encode("utf-8") == b"\n" + raw.replace(b"\r\n", b"\n")


def test_page_properties():
    with open(os.path.join(WEB, "index.html"), "rb") as f:
        raw = f.read().replace(b"\r\n", b"\n")
    assert raw.startswith(b"<!DOCTYPE html>\n") and raw.endswith(b"</html>\n")
    assert b'rawliteral"' not in raw
    raw.decode("ascii")  # no multi-byte characters (entities and \u escapes only)


def test_build_writes_header_once(tmp_path):
    gen = _gen()
    web = tmp_path / "web"
    web.mkdir()
    (web / "index.html").write_bytes(b"<html>x</html>\n")
    out = gen.build(str(web))
    assert out.endswith(os.path.join("src", "generated", "index_html.h"))
    with open(out, encoding="utf-8", newline="") as f:
        text = f.read()
    assert _literal(text) == "\n<html>x</html>\n"
    mtime = os.stat(out).st_mtime_ns
    gen.build(str(web))
    assert os.stat(out).st_mtime_ns == mtime   # unchanged content: file untouched


def test_four_tab_layout_and_device_endpoints():
    with open(os.path.join(WEB, "index.html"), encoding="ascii") as f:
        html = f.read()
    for tab in ("overview", "devices", "radio", "settings"):
        assert f'id="tab-btn-{tab}"' in html, f"missing tab button for {tab}"
        assert f'id="tab-{tab}"' in html, f"missing tab panel for {tab}"
    for endpoint in ("/api/status", "/api/picture", "/api/siren", "/api/smoke", "/api/save"):
        assert endpoint in html, f"missing {endpoint} call in index.html"
