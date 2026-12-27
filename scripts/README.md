# Scripts

Utility scripts for building, packaging, verifying, and deploying the puzzle collection.

## Overview

| Script | Purpose | When to use |
| --- | --- | --- |
| [`generate_web_site.py`](#generate_web_sitepy) | Generates the static HTML website (`index.html`, per-game player pages, icons, docs) in `build-web/`. | After an Emscripten build when previewing the web version locally, or automatically via `deploy_gh_pages.py`. |
| [`deploy_gh_pages.py`](#deploy_gh_pagespy) | Builds the Emscripten WebAssembly targets, generates the site, verifies all local links, and commits/pushes to a GitHub Pages branch. | When publishing an updated web build to GitHub Pages (`gh-pages`). |
| [`verify.py`](#verifypy) | Legacy Windows build and smoke-test script using MinGW64. | Quick local Windows build/solver sanity check (see caveats below). |

---

## `generate_web_site.py`

Generates the static web frontend inside `build-web/` on top of compiled Emscripten `.js`/`.wasm` outputs.

### What it does
1. Discovers all official puzzles from `src/games/*/CMakeLists.txt` and unfinished puzzles from `src/unfinished/CMakeLists.txt` (excluding `nullgame`).
2. Writes `build-web/index.html` — the main puzzle gallery page with cards, thumbnails, and links to each puzzle.
3. Writes `build-web/js/<game>.html` — a standalone WebAssembly player page for every official and unfinished puzzle, loading `../<game>.js` (or `../src/unfinished/<game>.js`) and embedding short instructions from `html/<game>.html` when present.
4. Copies puzzle thumbnails to `build-web/icons/<game>.png` (from `icons/<game>-96d24@2x.png`, falling back to `docs/img/<game>.png`).
5. Copies HTML/CSS documentation manuals from `docs/html/` to `build-web/doc/`.

### Prerequisites
- Python 3
- An existing `build-web/` directory containing the compiled Emscripten `.js` and `.wasm` files.

### Usage
Run from the repository root (takes no CLI arguments):

```bash
python scripts/generate_web_site.py
```

To preview the generated site locally:

```bash
python -m http.server 8000 --directory build-web
```

### When to use
- You compiled the Emscripten targets manually and want to regenerate the HTML wrapper pages, icons, or docs for local testing.
- You edited HTML templates/instructions/icons and want to refresh `build-web/` without running a full GitHub Pages deployment.

---

## `deploy_gh_pages.py`

End-to-end pipeline that compiles the WebAssembly build, generates the static site, validates all links and assets, and commits the deployable files to a GitHub Pages branch.

### What it does
1. **Emscripten build** (skipped with `--skip-build`):
   - Configures `build-web/` via `emcmake cmake -B build-web -G Ninja` if `build-web/build.ninja` does not already exist.
   - Runs `cmake --build build-web`.
   - On Windows, executes the build inside WSL (`wsl -d <distro> -u root bash -c ...`) after sourcing `<emsdk>/emsdk_env.sh`. On Linux/macOS, runs `bash` directly.
2. **Site generation:** Runs `scripts/generate_web_site.py`.
3. **Isolated worktree staging:** Creates a temporary `git worktree` for the target branch (creating an orphan branch if it does not exist), clears old files, creates `.nojekyll`, and copies only runtime web assets (`index.html`, root `*.js`/`*.wasm` excluding `nullgame.*`, `src/unfinished/*.js`/`*.wasm`, `js/`, `icons/`, `doc/`).
4. **Link & asset verification:** Parses `index.html` and every `js/*.html` to ensure all local `href`/`src` targets exist and every referenced `.js` file has a matching `.wasm` file. Aborts without committing if any link is broken.
5. **Commit & cleanup:** Commits changes to the target branch (`Deploy web build from <branch> (<sha>)`), optionally pushes to `origin` if `--push` is given, and removes the temporary worktree.

### Prerequisites
- Python 3 and Git
- Emscripten SDK (`emsdk`) and Ninja (on Windows, installed inside WSL; on Linux/macOS, installed natively) — not required when using `--skip-build`

### Usage
```bash
# Build, stage, verify, and commit locally to gh-pages (dry-run before pushing)
python scripts/deploy_gh_pages.py

# Build and immediately push to origin/gh-pages
python scripts/deploy_gh_pages.py --push

# Reuse an existing build-web/ compilation and only regenerate/deploy
python scripts/deploy_gh_pages.py --skip-build --push
```

### Options
| Flag | Default | Description |
| --- | --- | --- |
| `--branch <name>` | `gh-pages` | Target Git branch for deployment. |
| `--push` | off | Push the updated branch to `origin` after committing. |
| `--skip-build` | off | Skip the Emscripten build step and use existing `build-web/` binaries. |
| `--wsl-distro <name>` | `Ubuntu-24.04` | WSL distribution name to run Emscripten in (Windows only). |
| `--emsdk <path>` | `/opt/emsdk` | Path to the Emscripten SDK installation (inside WSL on Windows, or native on Linux/macOS). |

### When to use
- Whenever you are ready to publish a new web release to GitHub Pages.
- Omit `--push` first if you want to inspect the generated commit on the `gh-pages` branch before pushing.

---

## `verify.py`

Legacy Windows build and regression smoke-test script.

### What it does
1. Prepends `C:\MinGW\mingw64\bin` to `PATH`.
2. Runs `build.bat puzzles` and `cmake --build build`.
3. Runs auxiliary unit tests (`combi-test.exe 3 5`, `sort-test.exe`) and solver checks (`fifteensolver.exe`, `solosolver.exe`).
4. Verifies that key executables were produced in `build/` (`puzzles.exe`, `solo.exe`, `fifteen.exe`, `flip.exe`, `nullgame.exe`, `fuzzpuzz.exe`).

### Prerequisites
- Windows with MinGW64 installed at `C:\MinGW\mingw64\bin`
- Python 3, CMake, and `build.bat` in the repository root

### Usage
```bash
python scripts/verify.py
```

### When to use / Caveats
> **Note:** This script is currently out of date with the C++20 migration — `combi-test.exe` and `sort-test.exe` have been removed from the build, so running `verify.py` as-is will fail at the auxiliary test step unless those checks are updated or removed. For routine Windows verification, run `cmake --build build` directly instead.
