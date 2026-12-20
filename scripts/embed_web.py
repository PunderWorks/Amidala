"""embed_web.py — bake web/ HTML & /assets/* into gzipped PROGMEM arrays in include/web_pages.h.

Inlines <template data-svg="/assets/..."> SVG templates, injects CSP + shared
debug/power status banners, rewrites /assets/*.css and /assets/*.js links with
content-hash query parameters (?v=<8hex>), and gzip-9 compresses every HTML page
and referenced asset separately so shared CSS/JS isn't duplicated 23 times in flash.

Usage (standalone):
    python3 scripts/embed_web.py

Usage (PlatformIO pre-build):
    [env:esp32s3]
    extra_scripts = pre:scripts/embed_web.py
"""

import gzip
import hashlib
import os
import re

# (source path relative to web/, C++ variable name)
PAGES = [
    ("index.html",              "WEB_PAGE_HOME"),
    ("config/connectivity.html", "WEB_PAGE_CONFIG_CONNECTIVITY"),
    ("config/audio.html",       "WEB_PAGE_AUDIO"),
    ("config/rc-radio.html",    "WEB_PAGE_RC_RADIO"),
    ("config/drive.html",           "WEB_PAGE_DRIVE"),
    ("config/serial-strings.html",  "WEB_PAGE_SERIAL_STRINGS"),
    ("config/library.html",         "WEB_PAGE_LIBRARY"),
    ("config/servos.html",          "WEB_PAGE_SERVOS"),
    ("config/pins.html",            "WEB_PAGE_PINS"),
    ("config/serial-ports.html",    "WEB_PAGE_SERIAL_PORTS"),
    ("config/controllers.html",     "WEB_PAGE_CONTROLLERS"),
    ("droid-control.html",             "WEB_PAGE_DROID_CONTROL"),
    ("safety.html",                 "WEB_PAGE_SAFETY"),
    ("power.html",                  "WEB_PAGE_POWER"),
    ("sounds.html",                 "WEB_PAGE_SOUNDS"),
    ("sequences.html",              "WEB_PAGE_SEQUENCES"),
    ("network.html",                "WEB_PAGE_NETWORK"),
    ("power-circuit.html",          "WEB_PAGE_POWER_CIRCUIT"),
    ("monitor.html",                "WEB_PAGE_MONITOR"),
    ("update.html",                 "WEB_PAGE_UPDATE"),
    ("backup.html",                 "WEB_PAGE_BACKUP"),
    ("diagnostics.html",            "WEB_PAGE_DIAGNOSTICS"),
    ("debugging.html",              "WEB_PAGE_DEBUGGING"),
]

# Shared /assets/ stylesheets and scripts are served separately (gzipped +
# ?v=<hash> cache-busted) instead of being inlined per page.
_LINK_RE    = re.compile(r'[ \t]*<link rel="stylesheet" href="/assets/([\w.-]+\.css)">\n?')
_SCRIPT_RE  = re.compile(r'[ \t]*<script src="/assets/([\w.-]+\.js)"></script>\n?')
_SVG_TPL_RE = re.compile(r'[ \t]*<template([^>]*) data-svg="/assets/([\w./-]+\.svg)"></template>\n?')

# Content-Security-Policy injected into every page.
# 'unsafe-inline' is required for <script> blocks and onclick= handlers.
# 'unsafe-eval' is intentionally absent — we don't use eval/new Function.
_CSP = ("default-src 'self'; "
        "script-src 'self' 'unsafe-inline'; "
        "style-src 'self' 'unsafe-inline'; "
        "connect-src 'self'")
_CSP_TAG = f'<meta http-equiv="Content-Security-Policy" content="{_CSP}">\n'

# Debug-mode badge + DroidPowerSense banner, injected into every page in one
# shared /api/info poll (halving requests per page load).
_STATUS_BANNERS_TAG = """<script>
(function(){
  var timer=null;
  function showDebug(){
    if(document.getElementById('debugmode-badge'))return;
    var b=document.createElement('div');
    b.id='debugmode-badge';
    b.style.cssText='position:fixed;bottom:14px;right:14px;z-index:9999;'
      +'background:#8f2d3b;color:#fff;padding:.5rem .9rem;border-radius:6px;'
      +'font:600 10px/1.3 ui-monospace,"SF Mono",Menlo,monospace;letter-spacing:.08em;'
      +'box-shadow:0 2px 8px rgba(0,0,0,.35);pointer-events:none';
    b.textContent='\\u26a0 DEBUG MODE ACTIVE \\u2014 LOGGING TO SD';
    document.body.appendChild(b);
  }
  function showPower(d){
    if(location.pathname.indexOf('/power')===0)return;
    var a=d.poweralert,b=document.getElementById('power-banner');
    if(!a&&!d.powerstop){if(b)b.remove();return;}
    if(!b){
      b=document.createElement('a');
      b.id='power-banner';
      b.href='/power';
      document.body.insertBefore(b,document.body.firstChild);
    }
    var danger=d.powerstop||(a&&a.level==='danger');
    b.style.cssText='display:block;position:sticky;top:0;z-index:9998;margin:-24px -22px 16px;'
      +'padding:.6rem 1rem;font:600 12px/1.4 "Helvetica Neue",Helvetica,Arial,sans-serif;'
      +'letter-spacing:.03em;text-decoration:none;color:#fff;'
      +'background:'+(danger?'#a8323a':'#b7791f')+';box-shadow:0 2px 8px rgba(0,0,0,.25)';
    var t=(a?a.text:'Power');
    if(d.powerstop)t+=' \u2014 motors stopped until you resume';
    b.textContent='\u26a1 '+t+'  \u203a Power';
  }
  function check(){
    fetch('/api/info',{cache:'no-store'}).then(function(r){return r.ok?r.json():null;})
      .then(function(d){
        if(!d)return;
        if(d.debugmode)showDebug();
        if(d.power_seen&&location.pathname.indexOf('/power')!==0){
          showPower(d);
          if(!timer)timer=setInterval(check,3000);
        }
      }).catch(function(){});
  }
  if(document.readyState==='loading') document.addEventListener('DOMContentLoaded',check);
  else check();
})();
</script>
"""


def _format_bytes(name: str, data: bytes) -> list:
    lines = [f"static const uint8_t {name}[] = {{"]
    for i in range(0, len(data), 16):
        chunk = ",".join(f"0x{b:02x}" for b in data[i:i + 16])
        lines.append(f"  {chunk},")
    lines.append("};")
    return lines


def run(project_dir: str) -> None:
    web_dir  = os.path.join(project_dir, "web")
    out_path = os.path.join(project_dir, "include", "web_pages.h")

    def read_asset_text(name: str) -> str:
        with open(os.path.join(web_dir, "assets", name), encoding="utf-8") as f:
            return f.read()

    # Collect and compress every CSS/JS asset referenced across PAGES.
    asset_cache = {}
    for rel_path, _ in PAGES:
        with open(os.path.join(web_dir, rel_path), encoding="utf-8") as f:
            raw_html = f.read()
        for m in _LINK_RE.finditer(raw_html):
            asset_cache.setdefault(m.group(1), None)
        for m in _SCRIPT_RE.finditer(raw_html):
            asset_cache.setdefault(m.group(1), None)

    assets = []
    for name in sorted(asset_cache):
        raw = read_asset_text(name).encode("utf-8")
        digest = hashlib.sha256(raw).hexdigest()[:8]
        gz = gzip.compress(raw, compresslevel=9, mtime=0)
        mime = "text/css; charset=utf-8" if name.endswith(".css") else "application/javascript; charset=utf-8"
        var = "WEB_ASSET_" + re.sub(r"[^A-Za-z0-9]", "_", name).upper() + "_GZ"
        asset_cache[name] = digest
        assets.append((name, mime, var, gz))

    out = [
        "// web_pages.h — GENERATED.  Edit sources in web/ then run scripts/embed_web.py.",
        "// Do not edit this file directly.",
        "#pragma once",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "#include <string.h>",
        "",
        "struct WebAsset {",
        "    const char* uri;",
        "    const char* mime;",
        "    const uint8_t* data;",
        "    size_t len;",
        "};",
        "",
    ]

    total_gz = 0
    page_entries = []
    for rel_path, var_name in PAGES:
        with open(os.path.join(web_dir, rel_path), encoding="utf-8") as f:
            html = f.read()

        html = _LINK_RE.sub(
            lambda m: f'<link rel="stylesheet" href="/assets/{m.group(1)}?v={asset_cache[m.group(1)]}">\n',
            html,
        )
        html = _SCRIPT_RE.sub(
            lambda m: f'<script src="/assets/{m.group(1)}?v={asset_cache[m.group(1)]}"></script>\n',
            html,
        )
        html = _SVG_TPL_RE.sub(
            lambda m: f"<template{m.group(1)}>\n{read_asset_text(m.group(2)).strip()}\n</template>\n",
            html,
        )
        html = html.replace("<head>\n", f"<head>\n{_CSP_TAG}{_STATUS_BANNERS_TAG}", 1)

        gz = gzip.compress(html.encode("utf-8"), compresslevel=9, mtime=0)
        total_gz += len(gz)
        out.extend(_format_bytes(f"{var_name}_GZ", gz))
        out.append(f"static constexpr size_t {var_name}_GZ_LEN = sizeof({var_name}_GZ);")
        out.append("")
        page_entries.append((var_name, f"{var_name}_GZ", f"{var_name}_GZ_LEN"))

    for _name, _mime, var, gz in assets:
        total_gz += len(gz)
        out.extend(_format_bytes(var, gz))
        out.append("")

    out.append("static const WebAsset kWebAssets[] = {")
    for name, mime, var, _gz in assets:
        out.append(f'    {{"/assets/{name}", "{mime}", {var}, sizeof({var})}},')
    out.append("};")
    out.append("static constexpr size_t kWebAssetCount = sizeof(kWebAssets) / sizeof(kWebAssets[0]);")
    out.append("")

    out.append("static const WebAsset kWebPages[] = {")
    for var_name, gz_var, gz_len in page_entries:
        out.append(f'    {{"{var_name}", "text/html; charset=utf-8", {gz_var}, {gz_len}}},')
    out.append("};")
    out.append("static constexpr size_t kWebPageCount = sizeof(kWebPages) / sizeof(kWebPages[0]);")
    out.append("")

    out.extend([
        "inline const WebAsset* findWebAsset(const char* uri) {",
        "    if (!uri) return nullptr;",
        "    for (size_t i = 0; i < kWebAssetCount; i++) {",
        "        if (strcmp(kWebAssets[i].uri, uri) == 0) return &kWebAssets[i];",
        "    }",
        "    return nullptr;",
        "}",
        "",
    ])

    content = "\n".join(out)
    old = open(out_path, encoding="utf-8").read() if os.path.exists(out_path) else None
    if old != content:
        with open(out_path, "w", encoding="utf-8") as f:
            f.write(content)

    rel = os.path.relpath(out_path, project_dir)
    print(f"[embed_web] {rel}: {len(PAGES)} pages + {len(assets)} assets ({total_gz} bytes gzipped)")


# PlatformIO extra_script entry point
try:
    Import("env")               # noqa: F821 — injected by SCons
    run(env.subst("$PROJECT_DIR"))
except NameError:
    # Standalone CLI invocation only (so importing embed_web doesn't regenerate headers)
    if __name__ == "__main__":
        _here = os.path.dirname(os.path.abspath(__file__))
        run(os.path.dirname(_here))
