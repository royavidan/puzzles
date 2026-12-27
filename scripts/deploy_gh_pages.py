#!/usr/bin/env python3
"""
Build the Emscripten WebAssembly version of Puzzles (including the main
index.html gallery and per-game player pages), copy all assets required for
GitHub Pages into the `gh-pages` branch, verify zero broken links, and commit.

Usage:
    python scripts/deploy_gh_pages.py [--push] [--skip-build] [--wsl-distro Ubuntu-24.04] [--emsdk /opt/emsdk]
"""

import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD_WEB = os.path.join(ROOT, "build-web")
GEN_SITE = os.path.join(ROOT, "scripts", "generate_web_site.py")

ATTR_RE = re.compile(r'(?:href|src)="([^"]+)"')


def run(cmd, cwd=ROOT, check=True, capture=False):
    print(f"+ {cmd if isinstance(cmd, str) else ' '.join(cmd)}")
    return subprocess.run(
        cmd,
        cwd=cwd,
        check=check,
        text=True,
        capture_output=capture,
    )


def win_to_wsl_path(path: str) -> str:
    drive, rest = os.path.splitdrive(os.path.abspath(path))
    rest = rest.replace("\\", "/")
    if drive:
        return f"/mnt/{drive[0].lower()}{rest}"
    return rest


def build_web(wsl_distro: str, emsdk_dir: str) -> None:
    """Configure (if needed) and build all Emscripten targets into build-web/."""
    ninja_file = os.path.join(BUILD_WEB, "build.ninja")
    if os.name == "nt":
        wsl_root = win_to_wsl_path(ROOT)
        cmds = [
            f"source {emsdk_dir}/emsdk_env.sh >/dev/null 2>&1",
            f"cd '{wsl_root}'",
        ]
        if not os.path.exists(ninja_file):
            cmds.append("emcmake cmake -B build-web -G Ninja")
        cmds.append("cmake --build build-web")
        bash_cmd = " && ".join(cmds)
        run(["wsl", "-d", wsl_distro, "-u", "root", "bash", "-c", bash_cmd])
    else:
        cmds = [f"cd '{ROOT}'"]
        emsdk_env = os.path.join(emsdk_dir, "emsdk_env.sh")
        if os.path.exists(emsdk_env):
            cmds.insert(0, f"source '{emsdk_env}' >/dev/null 2>&1")
        if not os.path.exists(ninja_file):
            cmds.append("emcmake cmake -B build-web -G Ninja")
        cmds.append("cmake --build build-web")
        run(["bash", "-c", " && ".join(cmds)])


def generate_site() -> None:
    """Run scripts/generate_web_site.py to generate index.html, js/, icons/, doc/."""
    run([sys.executable, GEN_SITE])


def copy_site_assets(dest_dir: str) -> int:
    """
    Copy only the runtime files needed to serve the site on GitHub Pages
    into `dest_dir`. Returns the total number of files copied.
    """
    copied = 0

    # 1. Disable Jekyll so GitHub Pages serves .wasm/.js/.html files as-is
    nojekyll = os.path.join(dest_dir, ".nojekyll")
    with open(nojekyll, "w", encoding="utf-8") as f:
        f.write("")
    copied += 1

    # 2. Main index.html and favicon
    shutil.copy2(os.path.join(BUILD_WEB, "index.html"), os.path.join(dest_dir, "index.html"))
    copied += 1
    fav_src = os.path.join(BUILD_WEB, "favicon.webp")
    if os.path.isfile(fav_src):
        shutil.copy2(fav_src, os.path.join(dest_dir, "favicon.webp"))
        copied += 1

    # 3. Official puzzle .js and .wasm bundles at root (excluding nullgame)
    for ext in ("*.js", "*.wasm"):
        for src in sorted(glob.glob(os.path.join(BUILD_WEB, ext))):
            name = os.path.basename(src)
            if name.startswith("nullgame."):
                continue
            shutil.copy2(src, os.path.join(dest_dir, name))
            copied += 1

    # 4. Unfinished puzzle .js and .wasm bundles under src/unfinished/
    unfin_src = os.path.join(BUILD_WEB, "src", "unfinished")
    if os.path.isdir(unfin_src):
        unfin_dst = os.path.join(dest_dir, "src", "unfinished")
        os.makedirs(unfin_dst, exist_ok=True)
        for ext in ("*.js", "*.wasm"):
            for src in sorted(glob.glob(os.path.join(unfin_src, ext))):
                shutil.copy2(src, os.path.join(unfin_dst, os.path.basename(src)))
                copied += 1

    # 5. Subdirectories: js/ (HTML player pages), icons/ (PNG thumbnails), doc/ (manuals)
    for sub in ("js", "icons", "doc"):
        src_sub = os.path.join(BUILD_WEB, sub)
        dst_sub = os.path.join(dest_dir, sub)
        if os.path.isdir(src_sub):
            shutil.copytree(src_sub, dst_sub, dirs_exist_ok=True)
            for _, _, files in os.walk(dst_sub):
                copied += len(files)

    return copied


def verify_links(site_dir: str) -> None:
    """Verify every local href/src in index.html and js/*.html exists in site_dir."""
    html_files = [os.path.join(site_dir, "index.html")]
    html_files.extend(sorted(glob.glob(os.path.join(site_dir, "js", "*.html"))))

    broken = []
    for html_path in html_files:
        base_dir = os.path.dirname(html_path)
        with open(html_path, "r", encoding="utf-8", errors="ignore") as f:
            content = f.read()
        for target in ATTR_RE.findall(content):
            if target.startswith(("http://", "https://", "mailto:", "#", "javascript:", "data:")):
                continue
            clean = target.split("#", 1)[0].split("?", 1)[0]
            if not clean:
                continue
            resolved = os.path.normpath(os.path.join(base_dir, clean))
            if not os.path.exists(resolved):
                broken.append((os.path.relpath(html_path, site_dir), target))
            elif clean.endswith(".js"):
                wasm = resolved[:-3] + ".wasm"
                if not os.path.exists(wasm):
                    broken.append((os.path.relpath(html_path, site_dir), target[:-3] + ".wasm"))

    if broken:
        print("ERROR: Broken links/assets found in gh-pages output:", file=sys.stderr)
        for page, ref in broken[:25]:
            print(f"  {page} -> {ref}", file=sys.stderr)
        sys.exit(1)

    print(f"Verified {len(html_files)} HTML pages: 0 broken links or missing .wasm/.js assets.")


def branch_exists(branch: str) -> bool:
    res = subprocess.run(
        ["git", "show-ref", "--verify", "--quiet", f"refs/heads/{branch}"],
        cwd=ROOT,
    )
    return res.returncode == 0


def update_gh_pages(branch: str, do_push: bool) -> None:
    """Copy the web build into `branch` using an isolated temporary git worktree."""
    src_sha = run(["git", "rev-parse", "--short", "HEAD"], capture=True).stdout.strip()
    src_branch = run(["git", "rev-parse", "--abbrev-ref", "HEAD"], capture=True).stdout.strip()

    wt_parent = tempfile.mkdtemp(prefix="puzzles-gh-pages-")
    wt_dir = os.path.join(wt_parent, "worktree")
    try:
        if branch_exists(branch):
            run(["git", "worktree", "add", wt_dir, branch])
        else:
            run(["git", "worktree", "add", "--orphan", "-b", branch, wt_dir])

        # Clear existing files in the worktree (preserve .git)
        for entry in os.listdir(wt_dir):
            if entry == ".git":
                continue
            full = os.path.join(wt_dir, entry)
            if os.path.isdir(full) and not os.path.islink(full):
                shutil.rmtree(full)
            else:
                os.remove(full)

        copied = copy_site_assets(wt_dir)
        print(f"Copied {copied} web assets into {branch} worktree.")

        verify_links(wt_dir)

        run(["git", "add", "-A"], cwd=wt_dir)
        status = run(["git", "status", "--porcelain"], cwd=wt_dir, capture=True).stdout.strip()
        if not status:
            print(f"No changes to commit on `{branch}` (already up to date).")
        else:
            msg = f"Deploy web build from {src_branch} ({src_sha})"
            run(["git", "commit", "-m", msg], cwd=wt_dir)
            print(f"Committed updated web build to local branch `{branch}`.")

        if do_push:
            run(["git", "push", "origin", branch], cwd=wt_dir)
            print(f"Pushed `{branch}` to origin.")
        else:
            print(f"Done. To publish to GitHub Pages, run: git push origin {branch}")
    finally:
        subprocess.run(["git", "worktree", "remove", "--force", wt_dir], cwd=ROOT)
        shutil.rmtree(wt_parent, ignore_errors=True)


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Build the WebAssembly puzzles site and copy it to the gh-pages branch."
    )
    parser.add_argument("--branch", default="gh-pages", help="Target branch (default: gh-pages)")
    parser.add_argument("--push", action="store_true", help="Also push the branch to origin")
    parser.add_argument("--skip-build", action="store_true", help="Skip Emscripten compilation")
    parser.add_argument("--wsl-distro", default="Ubuntu-24.04", help="WSL distro with emsdk (Windows only)")
    parser.add_argument("--emsdk", default="/opt/emsdk", help="Path to emsdk inside WSL/Linux")
    args = parser.parse_args()

    if not args.skip_build:
        build_web(args.wsl_distro, args.emsdk)

    generate_site()
    update_gh_pages(args.branch, args.push)


if __name__ == "__main__":
    main()
