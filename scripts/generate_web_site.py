#!/usr/bin/env python3
"""
Generate a complete Simon Tatham's Portable Puzzle Collection website in build-web/:
  - build-web/index.html        (main gallery page matching chiark.greenend.org.uk/~sgtatham/puzzles/)
  - build-web/js/<game>.html    (desktop WASM player pages matching html/jspage.pl)
  - build-web/icons/            (game thumbnails)
  - build-web/doc/              (manual pages from docs/html/)
"""

import glob
import html
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD_WEB = os.path.join(ROOT, "build-web")

PUZZLE_RE = re.compile(
    r'puzzle\(\s*([a-z0-9_]+)\b(.*?)\)',
    re.DOTALL,
)


def parse_field(body: str, key: str) -> str:
    # Handle CMake line continuations (`\\\n`)
    cleaned = body.replace("\\\n", "")
    m = re.search(rf'\b{key}\s+"([^"]*)"', cleaned)
    return m.group(1) if m else ""


def load_games(cmake_paths, unfinished=False):
    games = []
    for path in sorted(cmake_paths):
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()
        for m in PUZZLE_RE.finditer(text):
            gid = m.group(1)
            if gid == "nullgame":
                continue
            body = m.group(2)
            displayname = parse_field(body, "DISPLAYNAME") or gid.capitalize()
            description = parse_field(body, "DESCRIPTION")
            objective = parse_field(body, "OBJECTIVE")
            games.append({
                "id": gid,
                "displayname": displayname,
                "description": description,
                "objective": objective,
                "unfinished": unfinished,
            })
    games.sort(key=lambda g: g["displayname"].lower())
    return games


def load_instructions(gid: str, objective: str):
    """Load short instructions from html/<gid>.html if present."""
    p = os.path.join(ROOT, "html", f"{gid}.html")
    docname = gid
    if os.path.exists(p):
        with open(p, "r", encoding="utf-8", errors="ignore") as f:
            lines = f.read().splitlines()
        if lines:
            header = lines[0]
            m = re.search(r'docname=([^:]+):', header)
            if m:
                docname = m.group(1)
            body = "\n".join(lines[1:]).strip()
            return body, docname
    return f"<p>{html.escape(objective)}</p>", docname


GAME_PAGE_TEMPLATE = """<!DOCTYPE html>
<html>
<head>
<meta http-equiv="Content-Type" content="text/html; charset=UTF-8" />
<meta name="viewport" content="width=device-width, initial-scale=1" />
<title>{title}, {unfinished_title}from Simon Tatham's Portable Puzzle Collection</title>
<link rel="icon" type="image/webp" href="../favicon.webp" />
<script>try{{if(localStorage.getItem("puzzles_dark_theme")==="1")document.documentElement.classList.add("dark-theme");}}catch(e){{}}</script>
<script defer type="text/javascript" src="{js_src}"></script>
<style>
#gamemenu {{
    margin-top: 0;
    margin-bottom: 0.375em;
    font-weight: bold;
    font-size: 0.8em;
    text-align: center;
}}
main {{
    text-align: center;
}}
#gamemenu ul {{
    list-style: none;
    display: flex;
    flex-wrap: wrap;
    justify-content: center;
    margin: 0;
    padding: 0.5px;
}}
#gamemenu li {{
    cursor: default;
    border: 1px solid rgb(180,180,180);
    margin: -0.5px;
    position: relative;
}}
#gamemenu li[role=separator] {{
    width: 1.5em;
    border: 0;
}}
#gamemenu li > * {{
    padding: 0.2em 0.75em;
    margin: 0;
    display: block;
}}
#gamemenu :disabled {{
    color: rgba(0,0,0,0.5);
}}
#gamemenu li > :hover:not(:disabled),
#gamemenu li > .focus-within {{
    background: rgba(0,0,0,0.3);
}}
@media (max-width:18em) {{
    .verbiage {{ display: none; }}
}}
#gamemenu ul ul {{
    display: none;
    position: absolute;
    top: 100%;
    left: 0;
    flex-direction: column;
    background: white;
    z-index: 50;
}}
#gamemenu ul ul.left {{
    left: inherit; right: 0;
}}
#gamemenu li li {{
    white-space: nowrap;
    text-align: left;
}}
#gamemenu ul ul ul {{
    top: 0; left: 100%;
}}
#gamemenu ul ul ul.left {{
    left: inherit; right: 100%;
}}
#gamemenu :hover > ul,
#gamemenu .focus-within > ul {{
    display: flex;
}}
#gamemenu button {{
    -moz-appearance: none;
    -webkit-appearance: none;
    appearance: none;
    font: inherit;
    color: inherit;
    background: initial;
    border: initial;
    text-align: inherit;
    width: 100%;
}}
#gamemenu .tick {{
    -moz-appearance: none;
    -webkit-appearance: none;
    appearance: none;
    margin: initial;
    font: inherit;
}}
#gamemenu .tick::before {{
    content: "\\2713";
}}
#gamemenu .tick:not(:checked) {{
    color: transparent;
}}
#gamemenu li > div:after {{
    content: url("data:image/svg+xml,%3Csvg%20xmlns='http://www.w3.org/2000/svg'%20width='10'%20height='10'%3E%3Cpolygon%20points='0,5,10,5,5,10'/%3E%3C/svg%3E");
    margin-left: 0.5em;
}}
#gamemenu li li > div:after {{
    content: url("data:image/svg+xml,%3Csvg%20xmlns='http://www.w3.org/2000/svg'%20width='10'%20height='10'%3E%3Cpolygon%20points='0,0,10,5,0,10'/%3E%3C/svg%3E");
    float: right;
}}
#statusbar {{
    overflow: hidden;
    text-align: left;
    white-space: nowrap;
    text-overflow: ellipsis;
    background: #d8d8d8;
    border-left: 2px solid #c8c8c8;
    border-top: 2px solid #c8c8c8;
    border-right: 2px solid #e8e8e8;
    border-bottom: 2px solid #e8e8e8;
    height: 1.2em;
}}
#dlgdimmer {{
    width: 100%;
    height: 100%;
    background: #000000;
    position: fixed;
    opacity: 0.3;
    left: 0;
    top: 0;
    z-index: 99;
}}
#dlgform {{
    width: 66.6667vw;
    opacity: 1;
    background: #ffffff;
    color: #000000;
    position: absolute;
    border: 2px solid black;
    padding: 20px;
    top: 10vh;
    left: 16.6667vw;
    z-index: 100;
}}
#dlgform h2 {{
    margin-top: 0px;
}}
#resizehandle {{
    position: absolute;
    z-index: 1;
    bottom: 0;
    right: 0;
    cursor: se-resize;
}}
#resizable {{
    position: relative;
    margin: 0 auto;
}}
#puzzlecanvas {{
    display: block;
    width: 100%;
    font-family: sans-serif;
}}
#apology {{
    padding: 0 1em 0 1em;
    margin: 1em;
    border: 2px solid red;
}}
.apology-title {{
    text-align: center;
}}
@media print {{
    #gamemenu, #resizehandle {{ display: none; }}
}}
html.dark-theme,
html.dark-theme body {{
    background: #181818;
    color: #e8e8e8;
}}
html.dark-theme a {{
    color: #8ab4f8;
}}
html.dark-theme a:visited {{
    color: #c58af9;
}}
html.dark-theme hr {{
    border-color: #3a3a3a;
}}
html.dark-theme #gamemenu li {{
    border-color: #4a4a4a;
}}
html.dark-theme #gamemenu :disabled {{
    color: rgba(255,255,255,0.4);
}}
html.dark-theme #gamemenu li > :hover:not(:disabled),
html.dark-theme #gamemenu li > .focus-within {{
    background: rgba(255,255,255,0.18);
}}
html.dark-theme #gamemenu ul ul {{
    background: #242424;
    color: #e8e8e8;
}}
html.dark-theme #gamemenu li > div:after,
html.dark-theme #gamemenu li li > div:after {{
    filter: invert(1);
}}
html.dark-theme #statusbar {{
    background: #242424;
    color: #e8e8e8;
    border-left-color: #1c1c1c;
    border-top-color: #1c1c1c;
    border-right-color: #3a3a3a;
    border-bottom-color: #3a3a3a;
}}
html.dark-theme #dlgdimmer {{
    opacity: 0.6;
}}
html.dark-theme #dlgform {{
    background: #242424;
    color: #e8e8e8;
    border-color: #666666;
}}
html.dark-theme #dlgform input,
html.dark-theme #dlgform select,
html.dark-theme #dlgform button {{
    background: #333333;
    color: #e8e8e8;
    border: 1px solid #666666;
}}
html.dark-theme #puzzlecanvas {{
    background: #262626;
}}
</style>
</head>
<body>
<h1 align="center">{title}</h1>
{unfinished_heading}
<h2 align="center">from Simon Tatham's Portable Puzzle Collection</h2>
{unfinished_para}
<hr>
<main id="puzzle" style="display: none">
<form id="gamemenu"><ul>
  <li><div tabindex="0">Game<ul>
    <li><button type="button" id="specific">Enter game ID...</button></li>
    <li><button type="button" id="random">Enter random seed...</button></li>
    <li><button type="button" id="save">Download save file...</button></li>
    <li><button type="button" id="load">Upload save file...</button></li>
    <li><button type="button" id="prefs">Preferences...</button></li>
  </ul></div></li>
  <li><div tabindex="0">Type<ul role="menu" id="gametype"></ul></div></li>
  <li role="separator"></li>
  <li><button type="button" id="new">New<span class="verbiage"> game</span></button></li>
  <li><button type="button" id="restart">Restart<span class="verbiage"> game</span></button></li>
  <li><button type="button" id="undo">Undo<span class="verbiage"> move</span></button></li>
  <li><button type="button" id="redo">Redo<span class="verbiage"> move</span></button></li>
  <li><button type="button" id="solve">Solve<span class="verbiage"> game</span></button></li>
  <li role="separator"></li>
  <li><button type="button" id="darkmode">Dark theme</button></li>
</ul></form>
  <div id="resizable">
  <canvas id="puzzlecanvas" tabindex="0"></canvas>
  <div id="statusbar"></div>
  <svg id="resizehandle" aria-label="resize" width="10" height="10">
    <title>Drag to resize the puzzle. Right-click to restore the default size.</title>
    <path d="M8.5,1.5l-7,7m7,-4l-4,4m4,-1l-1,1" stroke="currentColor" stroke-linecap="round"></path>
  </svg>
  </div>
  <p>
    Link to this puzzle:
    <a id="permalink-desc">by game ID</a>
    <a id="permalink-seed">by random seed</a>
  </p>
</main>
<div id="apology">
<p class="apology-title">Loading WebAssembly puzzle... If this message stays visible, make sure you are serving <code>build-web/</code> over HTTP (e.g. <code>python -m http.server 8000 --directory build-web</code>) rather than opening via <code>file://</code>.</p>
</div>
<hr>
{instructions}
<p align="center">
{doc_link}
<a href="../index.html">Back to main puzzles page</a>
</p>
</body>
</html>
"""


INDEX_TEMPLATE = """<!DOCTYPE html>
<html>
<head>
<meta http-equiv="Content-Type" content="text/html; charset=UTF-8" />
<meta name="viewport" content="width=device-width, initial-scale=1" />
<title>Simon Tatham's Portable Puzzle Collection</title>
<link rel="icon" type="image/webp" href="favicon.webp" />
<script>try{{if(localStorage.getItem("puzzles_dark_theme")==="1")document.documentElement.classList.add("dark-theme");}}catch(e){{}}</script>
<style>
body {{
    font-family: serif;
    margin: 1.5em auto;
    max-width: 1100px;
    padding: 0 1em;
    background: #ffffff;
    color: #000000;
}}
h1, h2 {{
    text-align: center;
}}
.puzzles-grid {{
    text-align: center;
}}
span.puzzle {{
    display: inline-block;
    vertical-align: top;
    width: 190px;
    margin: 0.6em 0.4em;
}}
span.puzzle table {{
    width: 100%;
    border-collapse: collapse;
}}
span.puzzle th {{
    font-size: 1.05em;
    padding-bottom: 0.2em;
}}
span.puzzle img {{
    margin: 0.4em auto;
    display: block;
    width: 150px;
    height: 150px;
    object-fit: contain;
    border: 0;
}}
span.puzzle .links {{
    font-size: 80%;
    padding: 0.15em 0;
}}
span.puzzle .summary {{
    font-size: 90%;
    padding-top: 0.2em;
}}
.unfinished-section {{
    margin-top: 2.5em;
    border-top: 1px solid #ccc;
    padding-top: 1em;
    text-align: center;
}}
.unfinished-links {{
    font-size: 95%;
}}
.theme-bar {{
    text-align: right;
    margin-bottom: 0.5em;
}}
#theme-toggle {{
    font: inherit;
    font-size: 0.85em;
    padding: 0.3em 0.8em;
    border: 1px solid #aaa;
    background: #f4f4f4;
    color: #111;
    border-radius: 4px;
    cursor: pointer;
}}
html.dark-theme,
html.dark-theme body {{
    background: #181818;
    color: #e8e8e8;
}}
html.dark-theme a {{
    color: #8ab4f8;
}}
html.dark-theme a:visited {{
    color: #c58af9;
}}
html.dark-theme hr {{
    border-color: #3a3a3a;
}}
html.dark-theme .unfinished-section {{
    border-top-color: #3a3a3a;
}}
html.dark-theme #theme-toggle {{
    background: #2b2b2b;
    color: #e8e8e8;
    border-color: #555;
}}
</style>
</head>
<body>
<div class="theme-bar"><button type="button" id="theme-toggle">Dark theme</button></div>
<script>
(function() {{
    var btn = document.getElementById("theme-toggle");
    function sync() {{
        btn.textContent = document.documentElement.classList.contains("dark-theme")
            ? "Light theme" : "Dark theme";
    }}
    sync();
    btn.onclick = function() {{
        var dark = document.documentElement.classList.toggle("dark-theme");
        try {{ localStorage.setItem("puzzles_dark_theme", dark ? "1" : "0"); }} catch (e) {{}}
        sync();
    }};
}})();
</script>
<h1>Simon Tatham's Portable Puzzle Collection</h1>
<p align="center">
Play all {count} puzzles directly in your browser (compiled from C++20 to WebAssembly).
Click any puzzle icon or <code>js</code> link to play, or <code>manual</code> to read the rules.
</p>
<hr>

<div class="puzzles-grid">
{spans}
</div>

<div class="unfinished-section">
<h2>Unfinished Puzzles</h2>
<p class="unfinished-links">{unfinished_links}</p>
</div>

<hr>
<p align="center" style="font-size: 85%;">
<a href="doc/index.html">Full Documentation Index</a>
</p>
</body>
</html>
"""


def main():
    if not os.path.isdir(BUILD_WEB):
        print(f"Error: {BUILD_WEB} does not exist. Build web targets first.", file=sys.stderr)
        sys.exit(1)

    js_dir = os.path.join(BUILD_WEB, "js")
    icons_dir = os.path.join(BUILD_WEB, "icons")
    doc_dir = os.path.join(BUILD_WEB, "doc")
    os.makedirs(js_dir, exist_ok=True)
    os.makedirs(icons_dir, exist_ok=True)
    os.makedirs(doc_dir, exist_ok=True)

    # Copy favicon
    favicon_webp = os.path.join(ROOT, "favicon.webp")
    if os.path.isfile(favicon_webp):
        shutil.copy2(favicon_webp, os.path.join(BUILD_WEB, "favicon.webp"))

    # Copy HTML manuals
    docs_html_src = os.path.join(ROOT, "docs", "html")
    if os.path.isdir(docs_html_src):
        for fn in os.listdir(docs_html_src):
            src = os.path.join(docs_html_src, fn)
            if os.path.isfile(src) and fn.endswith((".html", ".css")):
                shutil.copy2(src, os.path.join(doc_dir, fn))

    official = load_games(glob.glob(os.path.join(ROOT, "src", "games", "*", "CMakeLists.txt")), unfinished=False)
    unfinished = load_games([os.path.join(ROOT, "src", "unfinished", "CMakeLists.txt")], unfinished=True)

    spans = []
    for g in official:
        gid = g["id"]
        # Copy thumbnail
        icon_src = os.path.join(ROOT, "icons", f"{gid}-96d24@2x.png")
        if not os.path.exists(icon_src):
            icon_src = os.path.join(ROOT, "docs", "img", f"{gid}.png")
        icon_rel = ""
        if os.path.exists(icon_src):
            icon_name = f"{gid}.png"
            shutil.copy2(icon_src, os.path.join(icons_dir, icon_name))
            icon_rel = f"icons/{icon_name}"

        instructions, docname = load_instructions(gid, g["objective"])
        has_doc = os.path.exists(os.path.join(doc_dir, f"{docname}.html"))
        doc_href = f"doc/{docname}.html" if has_doc else "doc/index.html"
        doc_link_game = f'<a href="../{doc_href}">Full instructions</a> | ' if has_doc else ""

        # Generate build-web/js/<gid>.html
        page_html = GAME_PAGE_TEMPLATE.format(
            title=html.escape(g["displayname"]),
            unfinished_title="",
            js_src=f"../{gid}.js",
            unfinished_heading="",
            unfinished_para="",
            instructions=instructions,
            doc_link=doc_link_game,
        )
        with open(os.path.join(js_dir, f"{gid}.html"), "w", encoding="utf-8", newline="\n") as out:
            out.write(page_html)

        manual_part = f' | <a href="{doc_href}">manual</a>' if has_doc else ""
        img_tag = (
            f'<img alt="{html.escape(g["displayname"])}" title="{html.escape(g["description"])}" src="{icon_rel}" />'
            if icon_rel
            else f'<div style="height:150px;line-height:150px;border:1px solid #ccc;">{html.escape(g["displayname"])}</div>'
        )
        spans.append(
            f'<span class="puzzle"><table>'
            f'<tr><th>{html.escape(g["displayname"])}</th></tr>'
            f'<tr><td><a href="js/{gid}.html">{img_tag}</a></td></tr>'
            f'<tr><td class="links"><code>[</code> <a href="js/{gid}.html">js</a>{manual_part} <code>]</code></td></tr>'
            f'<tr><td class="summary">{html.escape(g["objective"])}</td></tr>'
            f'</table></span>'
        )

    unfinished_links = []
    for g in unfinished:
        gid = g["id"]
        instructions, _ = load_instructions(gid, g["objective"])
        page_html = GAME_PAGE_TEMPLATE.format(
            title=html.escape(g["displayname"]),
            unfinished_title="an unfinished puzzle ",
            js_src=f"../src/unfinished/{gid}.js",
            unfinished_heading='<h2 align="center">an unfinished puzzle</h2>',
            unfinished_para="<p align=\"center\"><em>This is an unfinished puzzle in the collection.</em></p>",
            instructions=instructions,
            doc_link="",
        )
        with open(os.path.join(js_dir, f"{gid}.html"), "w", encoding="utf-8", newline="\n") as out:
            out.write(page_html)
        unfinished_links.append(f'<a href="js/{gid}.html">{html.escape(g["displayname"])}</a>')

    index_html = INDEX_TEMPLATE.format(
        count=len(official),
        spans="\n".join(spans),
        unfinished_links=" | ".join(unfinished_links),
    )
    with open(os.path.join(BUILD_WEB, "index.html"), "w", encoding="utf-8", newline="\n") as out:
        out.write(index_html)

    print(f"Generated build-web/index.html + {len(official)} official & {len(unfinished)} unfinished game pages.")


if __name__ == "__main__":
    main()
