# C to C++ Migration Analysis & Detailed Plan

This document evaluates whether migrating this repository (Simon Tatham's Portable Puzzle Collection + Lennard Sprong's unreleased puzzles) from C to C++ is worthwhile, and provides a complete, step-by-step migration plan covering architecture, code, and build configurations.

---

## 1. Executive Summary & Verdict: Is It Worth It?

### Codebase Snapshot (Measured)

| Layer | Files | Lines of Code | Share |
|---|---:|---:|---:|
| `include/` | 11 | 1,811 | 1.0% |
| `src/core/` | 35 | 22,607 | 12.3% |
| `src/games/` (54 games) | 54 | 128,694 | 70.1% |
| `src/platform/` | 6 | 11,753 | 6.4% |
| `src/unfinished/` | 6 | 9,466 | 5.2% |
| `src/auxiliary/` | 17 | 6,873 | 3.7% |
| `ios/` | 18 | 2,398 | 1.3% |
| **Total** | **147** | **183,602** | **100%** |

### Short Answer

**Architecturally: YES — this codebase is already written in an object-oriented style in C**, and C++ maps almost 1-to-1 onto its core abstractions while eliminating thousands of lines of manual memory management and vtable boilerplate.

**Practically: IT DEPENDS on your goal:**

| Goal | Worth Migrating? | Recommended Approach |
|---|---|---|
| Maintain a long-term fork, add new games, refactor solvers/UI, or use this as a C++ engineering project | **Yes** | **Phased hybrid migration** (C++20 core + `LegacyGameAdapter` so games migrate one by one without breaking the build) |
| Stay closely synced with upstream Simon Tatham / `puzzles-unreleased` commits | **No** | Keep upstream C files intact; at most wrap the core in a C++ layer for new games only |
| Rewrite all 54 games (~128.7k LOC) at once in a single pass | **No** | High risk of subtle solver/generator regressions; always migrate incrementally |

---

## 2. Deep Architectural Evaluation

### 2.1 Is the Code Already OOP-Based?

**Yes — heavily.** Simon Tatham's puzzle architecture is a classic example of **hand-rolled OOP in C**:

1. **Polymorphic Game Interface (`struct game` in `include/puzzles.h`)**
   - A 44-member manual vtable of function pointers (`default_params`, `decode_params`, `encode_params`, `dup_game`, `free_game`, `interpret_move`, `execute_move`, `redraw`, `solve`, `print`, etc.) plus capability flags (`can_configure`, `can_solve`, `can_print`, `is_timed`, `wants_statusbar`).
   - Every one of the 54+ games implements this exact interface and exports a `const struct game` instance.
   - In C++, this is naturally an abstract base class `class Game` (with sensible default implementations for optional methods like `print()`, `solve()`, `encode_ui()`, `anim_length()`, eliminating dozens of `NULL` pointers and `false` flags per game).

2. **Polymorphic Rendering Backend (`struct drawing_api` + `struct drawing`)**
   - A 25-member manual vtable paired with `void *handle` (a manual `this` pointer) and `GET_HANDLE_AS_TYPE(dr, type)` casts.
   - Implemented by 7 backends: Windows GDI (`windows.c`), GTK (`gtk.c`), macOS Cocoa (`osx.m`), iOS UIKit (`ios.m`), Emscripten Canvas (`emcc.c`), NestedVM (`nestedvm.c`), and PostScript (`ps.c`).
   - In C++, this is a textbook `class DrawingBackend` interface with virtual methods—eliminating `void *handle`, `GET_HANDLE_AS_TYPE`, and manual API version-number hacks.

3. **Encapsulated Opaque Objects (`game_params`, `game_state`, `game_ui`, `game_drawstate`)**
   - Each game defines its own private `struct game_params`, `struct game_state`, `struct game_ui`, and `struct game_drawstate` inside its `.c` file and exposes only opaque pointers to `midend.c`.
   - Every game manually writes constructors (`new_*`), copy constructors (`dup_*`), and destructors (`free_*`).

4. **Tagged Unions & Manual Dynamic Containers**
   - `struct config_item` is a manual tagged union (`C_STRING`, `C_CHOICES`, `C_BOOLEAN`, `C_END`) with manually heap-allocated `char *sval` -> maps directly to `std::variant<std::string, ChoiceConfig, bool>`.
   - `struct preset_menu` manually manages `n_entries`, `entries_size`, and `sresize` -> maps directly to `std::vector<PresetMenuEntry>`.
   - `MOVE_UI_UPDATE`, `MOVE_NO_EFFECT`, `MOVE_UNUSED` are sentinel non-const `char[]` pointers returned from `interpret_move` -> maps cleanly to a typed `MoveResult` (`std::variant` or `enum class` + `std::string`).

---

### 2.2 Will C++ Simplify or Reduce Code and Duplication?

**Yes, significantly**—especially in lifecycle boilerplate, string building, and memory safety:

- **Manual memory management (4,239 call sites measured):**
  - `sfree`: 1,680 | `snewn`: 1,410 | `snew`: 557 | `dupstr`: 464 | `sresize`: 105 | `smalloc`: 16 | `srealloc`: 7
  - Replacing raw heap arrays and `char *` strings with `std::vector<T>`, `std::string`, and `std::unique_ptr<T>` eliminates most manual `free_*` and `dup_*` functions (C++ defaulted copy constructors and destructors handle deep copies and cleanup automatically).
  - *Estimated reduction*: **10%–20% fewer lines** in `midend.c` and across migrated games, with virtually zero leak/use-after-free risk on error paths.

- **Eliminating `COMBINED` build preprocessor hacks (60 files):**
  - Currently every game ends with `#ifdef COMBINED` boilerplate to rename `thegame` to `<gamename>`, and `list.c` includes CMake-generated `generated-games.h` with X-macros.
  - In C++, a simple `GameRegistry` (or explicit registration vector of `std::unique_ptr<Game>`) removes the `#ifdef COMBINED` split entirely.

- **Eliminating `free_params`/`dup_params`/`free_game`/`dup_game` boilerplate:**
  - Across 54 games, hundreds of lines are spent allocating, `memcpy`-ing, and freeing simple structs and flat arrays. With `std::vector` and value semantics, `clone()` becomes a 1-liner: `return std::make_unique<MyState>(*this);`.

- **String formatting & move encoding:**
  - Games repeatedly build move strings, game descriptions, and `encode_params` buffers using manual `sresize` loops and `sprintf` buffer-size math (`MAX_DIGITS`). `std::string` / `std::format` (C++20) makes this dramatically shorter and safer.

---

### 2.3 Is the Code Generic Enough for Templates or Inheritance?

Both apply—and in complementary places:

#### Where **Inheritance (Runtime Polymorphism)** Shines
- `Game` base class (54+ concrete games).
- `DrawingBackend` base class (7 platform/printing backends).
- `GameParams`, `GameState`, `GameUI`, `GameDrawState` polymorphic handles owned by `Midend` via `std::unique_ptr`.
- Optional mixins or intermediate base classes for common puzzle families (e.g., `GridGameBase` for rectangular-grid cursor/bounds/size logic, `LatinGameBase` for the 9 Latin-square puzzles).

#### Where **Templates & STL (Compile-Time Generics)** Shine
| Current C Utility | Usage Across Repo | C++ Replacement / Generic Design |
|---|---|---|
| `tree234.c` (`void *`, `cmpfn234`) | **21 files** | `std::set<T>` / `std::map<K, V>` for standard ordered sets; templated `Tree234<T, Compare>` only where indexed access (`index234`) is needed |
| `dsf.c` (`DSF`, `dsf_new_min`, `dsf_new_flip`) | **31 files** | RAII class `DSF` (or `DisjointSet<Mode>` template for standard / min-tracking / flip-tracking with zero runtime branching) |
| `arraysort` / `shuffle` / `swap_regions` (`void *`, `size_t`, `void *ctx`) | Core + many games | `std::sort`, `std::shuffle`, `std::swap` with lambdas (faster due to inlined comparators, fully type-safe) |
| `findloop.c` (`neighbour_fn_t` + `void *ctx`) | Core + loop games | `template <typename NeighbourFn>` taking a lambda directly |
| `tdq.c` (`tdq`) | **3 files** | Small RAII class `TodoQueue` backed by `std::vector<int>` |
| `combi.c` (`combi_ctx`) | Core + games | Lightweight C++ iterator / range (`Combinations(n, r)`) usable in range-for loops |
| `latin.c` (`latin.h`) | **9 files** | Reusable `LatinSolver` class/template with lambda callbacks instead of `void *ctx` |
| Flat 2D indexing (`grid[y * w + x]`) | **40+ games** | `Grid2D<T>` value-type wrapper with `(x, y)` indexing, bounds checks in debug, and `std::vector<T>` storage |

---

### 2.4 Costs, Risks, and Non-Goals to Consider

1. **Upstream Divergence**: Once files are renamed to `.cpp` and refactored, pulling fixes from upstream SGT Puzzles or `puzzles-unreleased` becomes manual.
2. **One Definition Rule (ODR) Hazard in `COMBINED` Builds**: In C, 54 games each define a different `struct game_state` in their own `.c` file and link together in `puzzles.exe`. In C++, defining different `struct game_state` types with external linkage in the same program violates ODR (undefined behavior). Every game's internal types **must** be placed in a per-game namespace (e.g., `namespace puzzles::solo`) or anonymous namespace.
3. **Platform FFI Boundaries**:
   - **macOS (`osx.m`) & iOS (`ios/*.m`)**: Objective-C cannot directly include C++ classes; they must either be compiled as Objective-C++ (`.mm`) or talk to the core through an `extern "C"` C ABI shim.
   - **Emscripten (`emcc.c`)**: Exported JS callbacks (`_mouseup`, `_mousedown`, `_key`, `_main`, etc.) must be declared `extern "C"` to prevent C++ name mangling.
   - **NestedVM (`nestedvm.c`)**: Targets an ancient MIPS GCC toolchain with poor/missing modern C++ support. Decide early whether to drop NestedVM or keep it behind a C ABI.
4. **C++ Macro & Keyword Collisions**:
   - `include/puzzles.h` defines `#define max(x,y)` and `#define min(x,y)` — these **break** `<algorithm>`, `<limits>`, and Windows headers in C++.
   - `new` appears as a C identifier **288 times across 6 files** (heavily in `undead.c` and `magnets.c`), and `class` appears **13 times across 3 files**.
5. **Solver/Generator Determinism**: Existing savefiles, game IDs, and random seeds (`random.c` SHA-1 PRNG) rely on exact arithmetic and evaluation order. Keep `random.c`'s algorithm bit-for-bit identical and verify with automated seed/solver regression tests.

---

## 3. Detailed Step-by-Step Migration Plan

The safest and highest-ROI strategy is a **6-phase incremental migration** using **C++20** (supported by your local MinGW64 `g++ 14.2.0`, MSVC 2022, Clang 16+, and Emscripten).

At the end of **every phase**, the entire project must still configure, compile, and pass verification.

---

### Phase 0: Baseline Verification & Safety Net

Before changing any language settings, establish a regression baseline so you can prove game generation and solving remain identical:

1. **Create a verification script** (e.g., `scripts/verify.ps1` or `scripts/verify.py`) that:
   - Builds `puzzles`, all individual games, all `*solver` binaries, `fuzzpuzz`, and all `src/auxiliary/*-test` binaries.
   - Runs every auxiliary unit test (`combi-test`, `divvy-test`, `findloop-test`, `hat-test`, `latin-test`, `penrose-test`, `penrose-legacy-test`, `sort-test`, `spectre-test`, `tree234-test`).
   - Runs a sample of solvers with fixed seeds/IDs and captures expected stdout outputs as golden files.
   - Runs `fuzzpuzz` for a short smoke-test pass across all games.
2. **Verify toolchain**: Confirm `C:\MinGW\mingw64\bin\g++.exe` (currently GCC 14.2.0) works alongside `gcc.exe` and `ninja.exe`.
3. **Commit current clean state** on the `cpp` branch before Phase 1 begins.

---

### Phase 1: Build System & Configuration Changes

Enable C++ alongside C so `.c` and `.cpp` files can coexist seamlessly during the transition.

#### 1.1 Root `CMakeLists.txt`
- Change `project(puzzles LANGUAGES C)` to:
  ```cmake
  project(puzzles
    LANGUAGES C CXX)

  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  ```
- Export `compile_commands.json` for IDE/clangd support:
  ```cmake
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
  ```

#### 1.2 `cmake/setup.cmake`
- Update `map_pathname` to apply `-fmacro-prefix-map` to `CMAKE_CXX_FLAGS` as well as `CMAKE_C_FLAGS` (checking `CMAKE_CXX_COMPILER_ID` and `CMAKE_CXX_COMPILER_FRONTEND_VARIANT`).
- Strip `-DNDEBUG` / `/DNDEBUG` from `CMAKE_CXX_FLAGS_MINSIZEREL`, `CMAKE_CXX_FLAGS_RELEASE`, and `CMAKE_CXX_FLAGS_RELWITHDEBINFO` (matching the existing C assertion policy).
- Update `puzzle(NAME ...)` and `solver(NAME ...)` so they automatically detect `.cpp` before `.c`:
  ```cmake
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${NAME}.cpp")
    set(game_src "${CMAKE_CURRENT_SOURCE_DIR}/${NAME}.cpp")
  elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${NAME}.c")
    set(game_src "${CMAKE_CURRENT_SOURCE_DIR}/${NAME}.c")
  elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${NAME}/${NAME}.cpp")
    set(game_src "${CMAKE_CURRENT_SOURCE_DIR}/${NAME}/${NAME}.cpp")
  else()
    set(game_src "${CMAKE_CURRENT_SOURCE_DIR}/${NAME}/${NAME}.c")
  endif()
  ```
- Allow `puzzle(NAME ...)` to accept an optional `SOURCES` multi-value argument so migrated games can split into multiple `.cpp` files (e.g., `game.cpp`, `solver.cpp`, `renderer.cpp`) cleanly inside `src/games/<game>/CMakeLists.txt`.

#### 1.3 Platform CMake Files (`cmake/platforms/*.cmake`)
- **`windows.cmake`**:
  - Mirror the MSVC warning suppressions (`/wd4244 /wd4267 /wd4018 /wd4146 /wd4305`) onto `CMAKE_CXX_FLAGS` if building with MSVC.
  - Add `NOMINMAX` and `WIN32_LEAN_AND_MEAN` to `add_compile_definitions(...)` to prevent Windows `<windows.h>` `min`/`max` macro collisions with `<algorithm>`.
  - Link `libstdc++` statically (optional, `-static-libgcc -static-libstdc++`) if you want standalone `.exe` files that run outside the MinGW64 `PATH`.
- **`unix.cmake`**:
  - Mirror `STRICT` flags onto `CMAKE_CXX_FLAGS` using C++-appropriate flags (`-Wall -Wextra -Wpedantic -Werror`, omitting C-only `-Wmissing-prototypes` and `-std=c99`).
- **`osx.cmake`**:
  - Enable `OBJCXX` language (`enable_language(OBJCXX)`) when `osx.m` is migrated to `osx.mm`, or keep `osx.m` calling an `extern "C"` bridge.
- **`emscripten.cmake`**:
  - Check `CMAKE_CXX_COMPILER MATCHES "em\\+\\+"` as well as `emcc`.
  - Apply `CMAKE_CXX_LINK_FLAGS` identically to `CMAKE_C_LINK_FLAGS` so `EXPORTED_FUNCTIONS` and WASM flags are preserved when linking C++ targets.
- **`nestedvm.cmake`**:
  - Document as legacy/C-only (or disable when C++ core is active).

#### 1.4 `build.bat`
- Pass `-DCMAKE_CXX_COMPILER=C:/MinGW/mingw64/bin/g++.exe` alongside `-DCMAKE_C_COMPILER=C:/MinGW/mingw64/bin/gcc.exe`:
  ```bat
  cmake -B build -G Ninja ^
    -DCMAKE_C_COMPILER=C:/MinGW/mingw64/bin/gcc.exe ^
    -DCMAKE_CXX_COMPILER=C:/MinGW/mingw64/bin/g++.exe
  ```

#### 1.5 `Puzzles.xcodeproj/project.pbxproj` (iOS)
- Set `CLANG_CXX_LANGUAGE_STANDARD = "c++20";` and `CLANG_CXX_LIBRARY = "libc++";` in Debug & Release build configurations.
- Rename `ios/ios.m` (and controllers that include C++ headers directly) to `.mm` only when they consume C++ headers, or keep them `.m` behind an `extern "C"` header.

#### 1.6 `icons/icons.cmake`
- Update `build_icon` source detection to check `${NAME}.cpp` before `${NAME}.c`.

---

### Phase 2: Make Public & Internal Headers C++-Safe

Before converting any `.c` file to `.cpp`, make all headers in `include/` and `src/core/` cleanly includable from both C and C++:

1. **Add `extern "C"` guards** to every C header in `include/` (`puzzles.h`, `grid.h`, `latin.h`, `loopgen.h`, `matching.h`, `tree234.h`, `version.h`, `hat.h`, `penrose.h`, `penrose-legacy.h`, `spectre.h`) and `src/core/*-internal.h` / `src/platform/gtk/gtk.h`:
   ```c
   #ifdef __cplusplus
   extern "C" {
   #endif
   /* ... declarations ... */
   #ifdef __cplusplus
   }
   #endif
   ```
2. **Fix `min`/`max` macros in `include/puzzles.h` (lines 25–30)**:
   - Wrap `#define max(x,y)` and `#define min(x,y)` in `#ifndef __cplusplus`, and in C++ provide `std::min` / `std::max` (or `using std::min; using std::max;` / templated inline helpers so mixed-type calls like `max(int, size_t)` don't fail deduction).
3. **Fix `snew` / `snewn` / `sresize` macros**:
   - They already cast `(type *) smalloc(...)`, which is valid in C++ for POD/trivial types—keep them during the transition, then phase them out as types become non-trivial C++ classes (since `smalloc` does not run constructors!).
4. **Fix `const`-correctness in headers**:
   - Audit string literals passed to `char *` parameters (illegal in C++11+ without `const char *`).
5. **Smoke test**: Create a tiny dummy `.cpp` test file that `#include`s every header in `include/` and verify it compiles cleanly with `g++ -std=c++20 -Wall -Wextra`.

---

### Phase 3: Compile Core & Platform as C++ (Mechanical Port)

Convert `src/core/` and `src/platform/` files from `.c` to `.cpp` **without changing behavior yet** (one subsystem at a time, committing after each green build):

1. **Rename C++ keyword collisions first** (can be done while still `.c`):
   - Rename variable `new` -> `new_state` / `new_val` / `next` (288 occurrences across 6 files: primarily `undead.c`, `magnets.c`, and a few others).
   - Rename variable `class` -> `cls` / `equiv_class` (13 occurrences across 3 files).
   - Check `final` (4 occurrences in 1 file) if ever used in a class context.
2. **Convert `src/core/*.c` -> `src/core/*.cpp`** in dependency order:
   - Tier 1 (leaf utilities): `malloc.cpp`, `version.cpp`, `sort.cpp`, `tdq.cpp`, `dsf.cpp`, `combi.cpp`, `random.cpp`, `tree234.cpp`, `matching.cpp`, `findloop.cpp`, `laydomino.cpp`, `divvy.cpp`.
   - Tier 2 (geometry & grids): `draw-poly.cpp`, `grid.cpp`, `latin.cpp`, `loopgen.cpp`, `penrose.cpp`, `penrose-legacy.cpp`, `hat.cpp`, `spectre.cpp`.
   - Tier 3 (engine): `misc.cpp`, `drawing.cpp`, `ps.cpp`, `printing.cpp`, `midend.cpp`, `nullfe.cpp`, `no-icon.cpp`, `list.cpp`, `fuzzpuzz.cpp`.
3. **Common mechanical C-to-C++ fixes you will encounter**:
   - **Implicit `void *` conversions**: C allows `int *p = malloc(...)` or `ctx_t *c = vctx;`; C++ requires `static_cast<ctx_t *>(vctx)`.
   - **Implicit `int`-to-`enum` conversions**: C allows assigning `int` to an `enum` variable or incrementing an `enum` (`e++`); C++ requires explicit casts or `int` storage.
   - **C99 designated initializers**: Out-of-order `.field = val` or array `[IDX] = val` initializers are non-standard in C++20; reorder struct initializers to declaration order and convert indexed array initializers to ordered lists or `constexpr` helper functions.
   - **String literals to `char *`**: Change to `const char *`.
   - **Forward `static` declarations / `extern const` linkage**: In C++, `const` globals have **internal** linkage by default (unlike C's external linkage!). Any `const game thegame = { ... };` or `const game solo = { ... };` must be explicitly `extern const game ...` when compiled as C++.
   - **Variable-Length Arrays (VLAs)**: Replace any C99 stack VLAs (`int buf[n];`) with `std::vector<int> buf(n);`.
4. **Keep `extern "C"` on all public `puzzles.h` functions** so unconverted `.c` games and `src/auxiliary/*.c` continue linking cleanly against the C++ `core` and `common` libraries!
5. **Run Phase 0 verification script** after each tier.

---

### Phase 4: Modernize the Core Architecture (Idiomatic C++20)

Now introduce real C++ abstractions in `include/` and `src/core/` while preserving backward compatibility for unmigrated C games.

#### 4.1 Core Utility Modernization
- **`include/puzzles/grid2d.hpp`**: Header-only `template <typename T> class Grid2D` for 2D grids with `(x, y)` access, bounds-checked `.at(x, y)`, `.width()`, `.height()`, and flat-buffer interop.
- **`DSF` (`src/core/dsf.cpp`)**: Turn `DSF` into a C++ class with RAII (`std::vector<int>`), keeping thin `extern "C"` wrappers (`dsf_new`, `dsf_free`, etc.) until all C games are migrated.
- **`TodoQueue` (`tdq.cpp`) & `Combinations` (`combi.cpp`)**: Same pattern—modern C++ classes with temporary C wrappers.
- **`Tree234<T, Compare>` (`tree234.hpp`)**: Templated balanced tree for call sites needing `index234` order-statistics; use `std::set` / `std::map` elsewhere.
- **`findloop` (`findloop.hpp`)**: Add a templated overload `findloop_run(int nvertices, NeighbourFn &&fn)` that accepts a lambda directly.
- **`RandomState` (`random.cpp`)**: Wrap the SHA-1 PRNG in a C++ class satisfying C++ `UniformRandomBitGenerator` so it works directly with `std::shuffle` while preserving exact deterministic output!

#### 4.2 Polymorphic `DrawingBackend` Interface
Replace `struct drawing_api` + `void *handle` with:
```cpp
namespace puzzles {

class DrawingBackend {
public:
    virtual ~DrawingBackend() = default;
    virtual void draw_text(int x, int y, FontType font, int size,
                           int align, int colour, std::string_view text) = 0;
    virtual void draw_rect(int x, int y, int w, int h, int colour) = 0;
    virtual void draw_line(int x1, int y1, int x2, int y2, int colour) = 0;
    virtual void draw_polygon(std::span<const int> coords, int fill, int outline) = 0;
    virtual void draw_circle(int cx, int cy, int r, int fill, int outline) = 0;
    // ... remaining drawing & printing methods with default no-op implementations ...
};

} // namespace puzzles
```
Provide a `CapiDrawingAdapter` that bridges existing C `drawing_api` callers/backends during the transition.

#### 4.3 Polymorphic `Game` Interface + `LegacyGameAdapter`
Define clean abstract base classes in `include/puzzles/game.hpp`:
```cpp
namespace puzzles {

struct GameParams {
    virtual ~GameParams() = default;
    virtual std::unique_ptr<GameParams> clone() const = 0;
};

struct GameState {
    virtual ~GameState() = default;
    virtual std::unique_ptr<GameState> clone() const = 0;
};

struct GameUI {
    virtual ~GameUI() = default;
};

struct GameDrawState {
    virtual ~GameDrawState() = default;
};

class Game {
public:
    virtual ~Game() = default;
    virtual std::string_view name() const = 0;
    virtual std::unique_ptr<GameParams> default_params() const = 0;
    virtual std::string encode_params(const GameParams &p, bool full) const = 0;
    virtual void decode_params(GameParams &p, std::string_view s) const = 0;
    // ... core required virtual methods ...

    // Optional capabilities with sensible defaults (no more NULL function pointers!):
    virtual bool can_solve() const { return false; }
    virtual std::expected<std::string, std::string> solve(...) const { return {}; }
    virtual bool can_print() const { return false; }
    virtual bool is_timed() const { return false; }
};

} // namespace puzzles
```
- Write `LegacyGameAdapter final : public Game` that wraps any legacy `const ::game *` C vtable.
- Write `GameRegistry` so `Midend` works exclusively against `puzzles::Game`—whether a game is still in C (wrapped by `LegacyGameAdapter`) or already migrated to C++!

#### 4.4 Modernize `Midend` (`src/core/midend.cpp`)
- Replace raw arrays for undo/redo state history with `std::vector<std::unique_ptr<GameState>>`.
- Replace `config_item *` arrays with `std::vector<ConfigItem>` using `std::variant`.
- Replace `preset_menu` linked/resized structs with `std::vector<PresetMenuEntry>`.
- Replace `char *` ownership juggling with `std::string` and `std::optional<std::string>`.

---

### Phase 5: Incremental Game-by-Game Migration (`src/games/<game>/`)

Because `LegacyGameAdapter` isolates `Midend` from individual games, you can migrate the 54 games **one at a time**, in waves, verifying after each game.

#### Recommended Game Directory Layout (Once Migrated)
Because each game already has its own folder and `CMakeLists.txt` (`src/games/<game>/`), complex games (2,000–4,000 LOC) can be split cleanly:
```text
src/games/solo/
  CMakeLists.txt
  params.hpp        # SoloParams : GameParams
  state.hpp         # SoloState : GameState (uses Grid2D<int>, std::vector)
  solver.cpp        # Solver logic (also reused by solosolver target)
  generator.cpp     # Puzzle generation
  renderer.cpp      # Drawing & animation
  solo_game.cpp     # SoloGame : Game + registration
```
Smaller games (<800 LOC, like `fifteen`, `flip`, `cube`) can stay in a single `<game>.cpp` inside `namespace puzzles::<game>`.

#### Recommended Rollout Order
1. **Wave 1 — Pilot (3 games)**: `nullgame`, `fifteen`, `flip` (small, no solver/grid dependencies—validates `Game` interface, `GameRegistry`, and `CMakeLists.txt` multi-file pattern).
2. **Wave 2 — Simple grid games (~15 games)**: `cube`, `flood`, `guess`, `inertia`, `mines`, `mosaic`, `net`, `netslide`, `pegs`, `range`, `rect`, `samegame`, `sixteen`, `twiddle`, `untangle`.
3. **Wave 3 — Solver & DSF games (~20 games)**: `abcd`, `ascent`, `blackbox`, `boats`, `bricks`, `bridges`, `clusters`, `crossing`, `dominosa`, `filling`, `galaxies`, `lightup`, `magnets`, `map`, `palisade`, `pattern`, `pearl`, `rome`, `seismic`, `signpost`, `singles`, `slant`, `spokes`, `sticks`, `subsets`, `tents`, `tracks`, `undead`, `unruly`.
4. **Wave 4 — Latin-square & Complex Grid/Topology games (~10 games)**: `keen`, `mathrax`, `salad`, `solo`, `towers`, `unequal` (sharing a new `LatinSolver`), plus `loopy` / `grid.h`-based games.
5. **Wave 5 — Unfinished & Auxiliary**: `src/unfinished/*` and `src/auxiliary/*` (migrating auxiliary tests to a lightweight C++ test runner like Catch2 or doctest, or keeping standalone executables).

#### Rules for Every Migrated Game
- Wrap all game-internal types in `namespace puzzles::<game>` (eliminates ODR violations in `COMBINED` builds).
- Replace `snew`/`snewn`/`sresize`/`sfree`/`dupstr` with `std::vector`/`std::string`/`std::unique_ptr`.
- Preserve `STANDALONE_SOLVER` builds cleanly (either link `solver.cpp` directly into `<game>solver` without GUI dependencies, or keep a clean solver-only library target).
- Run golden seed & solver output comparison before merging each game.

---

### Phase 6: Platform Frontends & Final Cleanup

1. **Migrate platform frontends**:
   - `src/platform/windows/windows.c` -> `windows.cpp` (implement `WindowsDrawingBackend : public DrawingBackend`, RAII wrappers for GDI `HPEN`/`HBRUSH`/`HBITMAP`/`HDC` handles).
   - `src/platform/gtk/gtk.c` -> `gtk.cpp`.
   - `src/platform/osx/osx.m` -> `osx.mm` (Objective-C++).
   - `src/platform/emscripten/emcc.c` -> `emcc.cpp` (keep `extern "C"` on all JS-exported functions).
   - `ios/ios.m` -> `ios/ios.mm` (or keep thin C ABI).
2. **Remove transition scaffolding**:
   - Delete `LegacyGameAdapter` and `CapiDrawingAdapter`.
   - Delete `src/core/malloc.cpp` (`smalloc`/`snew`/`snewn`/`sresize`/`sfree`/`dupstr`), `src/core/list.c`, and `write_generated_games_header()` / `COMBINED` preprocessor macros.
   - Remove `extern "C"` wrappers from internal headers (keep `extern "C"` only at true FFI boundaries like Emscripten JS exports).
   - Remove `C` from `project(puzzles LANGUAGES CXX)` in `CMakeLists.txt` (if no `.c` files remain).
3. **Enable strict C++ warnings** (`-Wall -Wextra -Wpedantic -Wshadow -Wconversion` on GCC/Clang; `/W4` on MSVC) and run AddressSanitizer/UBSan (`-fsanitize=address,undefined`) across `fuzzpuzz` and all unit tests.

---

## 4. Repo-Specific Gotchas Checklist

| Hazard | Where | Mitigation |
|---|---|---|
| `#define min` / `#define max` | `include/puzzles.h:25-30` | Guard with `#ifndef __cplusplus`; add `NOMINMAX` on Windows |
| ODR violation on `struct game_state` etc. | All 54 games in `COMBINED` build | Put each game's structs/classes in `namespace puzzles::<game>` |
| `const` internal linkage in C++ | `const game thegame` / `const game <name>` | Explicitly write `extern const game ...` until replaced by `GameRegistry` |
| C++ keyword collisions | `new` (288 hits / 6 files), `class` (13 hits / 3 files) | Rename identifiers before switching `.c` -> `.cpp` |
| Non-const sentinel strings | `MOVE_UI_UPDATE`, `MOVE_NO_EFFECT`, `MOVE_UNUSED` | Replace with typed `MoveResult` in Phase 4 |
| `puzzles.rc` resource compiler | `src/platform/windows/puzzles.rc` | `windres` / `rc.exe` is C-preprocessor only; keep `include/version.h` pure C/preprocessor |
| Emscripten name mangling | `cmake/platforms/emscripten.cmake` | Wrap all `emcc_export_list` functions in `extern "C"` |
| Objective-C interop | `osx.m`, `ios/*.m` | Convert to `.mm` (Objective-C++) or use a C ABI header |
| Deterministic PRNG & savefiles | `src/core/random.c`, `midend.c` | Keep SHA-1 PRNG math identical; regression-test savefile load/save |

---

## 5. Effort Estimate & Recommendation

| Phase | Scope | Rough Effort | Risk |
|---|---|---:|---|
| Phase 0: Baseline tests | Verification script + golden outputs | 0.5–1 day | Low |
| Phase 1–2: CMake + C++-safe headers | Build config + header guards | 1–2 days | Low |
| Phase 3: Compile core as C++ | Mechanical `.c` -> `.cpp` for `src/core/` | 2–4 days | Low–Medium |
| Phase 4: Idiomatic C++ core + `LegacyGameAdapter` | `Game`, `DrawingBackend`, `Midend`, `DSF`, `Grid2D` | 1–2 weeks | Medium |
| Phase 5: Migrate 54 games | Incremental, ~0.5–2 hours per game | 4–8 weeks | Medium (mitigated by per-game migration) |
| Phase 6: Platform frontends + cleanup | `windows.cpp`, `gtk.cpp`, remove legacy shims | 1–2 weeks | Low–Medium |

### Final Recommendation

**Yes, it is worth migrating—if you stop at the right depth per phase:**
- **Phases 0–4 deliver ~80% of the architectural benefit in ~20% of the effort.** Once `include/`, `src/core/`, `DrawingBackend`, `Game`, and `LegacyGameAdapter` are in clean C++20, you immediately get RAII, type-safe containers, a modern `Game` interface for any **new** games you write, and clean platform backends—without being forced to rewrite all 128k lines of legacy game code up front.
- From there, migrate individual games in Phase 5 **on demand** (starting with games you actively want to extend, fix, or study) rather than treating all 54 games as a mandatory upfront wall.
