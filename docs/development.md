# Developing tiny_schema++

## Building the documentation

The manual uses [Sphinx](https://www.sphinx-doc.org/),
[MyST Markdown](https://myst-parser.readthedocs.io/), and the
[Furo theme](https://pradyunsg.me/furo/).
[Breathe](https://breathe.readthedocs.io/) renders Doxygen's C++ output alongside
the guides. Documentation dependencies are separate from the C++ library build.

Install Doxygen 1.11.0 (the version used in documentation CI) and Python 3.11 or
newer. With Doxygen available on `PATH`, run these commands from the repository:

```sh
python -m venv build/docs-venv
source build/docs-venv/bin/activate
python -m pip install -r docs/requirements.txt
python -m sphinx -b html -W --keep-going -d build/docs/doctrees docs build/docs/html
```

On Windows, activate the environment with `build\docs-venv\Scripts\Activate.ps1`
in PowerShell. If you use conda or micromamba, you can obtain the pinned Doxygen
with `conda install -c conda-forge doxygen=1.11.0` in your documentation environment.

The Sphinx build runs Doxygen automatically. Open `build/docs/html/index.html`
to view the generated site.

### Live preview

After installing the dependencies above, run:

```sh
./build_docs.sh
```

The script builds the docs, opens `http://127.0.0.1:8000` in your default browser,
and automatically rebuilds and reloads the page when you edit the Markdown,
documentation configuration, C++ headers, examples, or the schema extension.
Press `Ctrl+C` to stop.
It uses `build/docs-venv/bin/python` when that environment exists, otherwise
`python` from your current environment. You can invoke the script from any
working directory; its paths are relative to the repository.

Extra arguments are passed to `sphinx-autobuild`. For example, choose another
port with `./build_docs.sh --port 8001`, or let it select a free port with
`./build_docs.sh --port 0`. Generated files remain under `build/docs/`, outside
the watched source directories.

Edit guides in `docs/` and API contracts in the modular headers. The pages under
`docs/api/` select the public declarations to render. Internal `detail` namespaces
and the duplicate single-header distribution are excluded from extraction.
Generated HTML and XML belong in the build tree and are not committed.

### Schema directive

`python/tiny_schema_sphinx.py` implements the reusable `tiny-schema` directive;
`python/tiny_schema_sphinx_assets/` holds its styles and navigation script.
It shares export validation and default decoding with `scripts/render_schema.py`
through `python/tiny_schema_export.py`.
Its [integration guide](advanced/schema-export.md#sphinx-extension) explains how
applications can include their own exported schemas. Run its tests with the
documentation dependencies installed:

```sh
python -m unittest discover -s tests -p 'test_*.py'
```

The tests cover both renderers, including reference scopes, escaped text, and
encoded defaults. Small Sphinx projects in temporary directories also check
native rendering, diagnostics, and rebuilds after changing an export.
Documentation CI runs these before building the full manual.

`docs/examples/data/simulation-schema.toml` is the committed export used in the
schema-rendering example. If the C++ binding in that example changes, compile its
`main.cpp`, run it with `--export-schema`, and copy the resulting `schema.toml`
over this fixture. Sphinx itself does not run the application.

Likewise, `docs/examples/data/meta-schema.toml` comes from the complete program in
[the meta-schema example](examples/meta-schema.md). Regenerate it when
`exported_schema_schema()` changes.

### Publishing to GitHub Pages

The **Documentation** workflow builds the Sphinx site with warnings treated as
errors and saves a `documentation-html` artifact. Successful builds on `main`
also upload `build/docs/html` as a Pages artifact and deploy it using the
`github-pages` environment. Pull requests and other branches only build the docs.

To enable deployment for the repository:

1. Open **Settings → Pages**.
2. Under **Build and deployment → Source**, select **GitHub Actions**.
3. Push the workflow to `main`, or select **Actions → Documentation → Run workflow**
   with `main` selected if the workflow is already present there.

Use the existing Documentation workflow; no additional Jekyll workflow is needed.
Publishing directly from the source `docs/` directory invokes Jekyll, which does
not understand the Sphinx directives and may interpret C++ `{{...}}` initializers
as Liquid templates. The Pages artifact contains the generated HTML, assets, and
the `.nojekyll` marker supplied by Sphinx.

The deployment job reports the published URL in GitHub Actions. See GitHub's
[publishing source instructions](https://docs.github.com/en/pages/getting-started-with-github-pages/configuring-a-publishing-source-for-your-github-pages-site#publishing-with-a-custom-github-actions-workflow)
for the repository setting.

## Single-header distribution

The repository maintains a generated single-header distribution at
`single_include/tiny_schema.hpp`. It expands the public umbrella header and all
project-local headers while leaving the external `<toml++/toml.hpp>` dependency
as an ordinary include.

Regenerate it after changing a modular header:

```sh
python scripts/amalgamate.py
python scripts/amalgamate.py --check
```

Install and enable the repository's pre-commit hooks:

```sh
python -m pip install pre-commit
pre-commit install
```

The pinned `clang-format` hook downloads and manages its own formatter version;
no system `clang-format` installation is required.

The hooks run `clang-format` on changed C++ files and regenerate the single
header when modular headers change. If regeneration changes the header, the
commit stops so the updated artifact can be reviewed and staged explicitly.
Run all hooks manually with `pre-commit run --all-files`. CI performs the
single-header check for contributors who do not install the hooks.

CI checks that the committed single header is current and compiles it separately
from the modular headers.

## Build and tests

The CMake interface target `tiny_schema::tiny_schema` supplies the include path,
C++20 requirement, and toml++ dependency. CMake also writes
`compile_commands.json` to the build directory by default. It contains the
resolved include paths and compile-time definitions used by each target, so
clangd can use the same commands as the build. Point clangd at that directory
with `--compile-commands-dir=build`, or link `build/compile_commands.json` into
the repository root if your editor expects it there. Set
`-DTINY_SCHEMA_EXPORT_COMPILE_COMMANDS=OFF` to disable this export.

The target reuses an existing
`tomlplusplus::tomlplusplus` target or an installed toml++ package, otherwise
fetches toml++ v3.4.0. There are no library source files to compile. Leave toml++
in its default header-only mode.

For a sibling checkout, specify a build directory when adding the library:

```cmake
add_subdirectory("../tiny_schema++" "${CMAKE_CURRENT_BINARY_DIR}/tiny_schema++")
target_link_libraries(my_app PRIVATE tiny_schema::tiny_schema)
```

Without CMake, add `include/` and the toml++ include directory to your compiler's
include paths and enable C++20. The format-independent `schema.hpp` header itself
only needs the standard library.

Build the tests and runnable simulation example from the repository root:

```sh
cmake -S . -B build -DTINY_SCHEMA_BUILD_TESTS=ON -DTINY_SCHEMA_BUILD_EXAMPLES=ON
cmake --build build
ctest --test-dir build --output-on-failure
./build/tiny_schema_simulation examples/simulation.toml effective.toml
```

Build options default to `OFF`. Tests reuse or fetch doctest v2.4.11
and cover validation, signed 64-bit boundaries, typed loading and writing,
nested round trips, the simulation example, file I/O failures, and use from
multiple translation units. `TINY_SCHEMA_BUILD_SINGLE_HEADER_TEST` compiles
the generated single-header distribution independently.

For offline builds, configure with local dependency source directories:

```sh
cmake -S . -B build -DTINY_SCHEMA_BUILD_TESTS=ON \
  -DFETCHCONTENT_SOURCE_DIR_TOMLPLUSPLUS=/path/to/tomlplusplus \
  -DFETCHCONTENT_SOURCE_DIR_DOCTEST=/path/to/doctest
```

The doctest path is only needed when building tests without an installed doctest
package or target. Both paths should point to dependency source roots containing
their `CMakeLists.txt` files.

### Randomized and fuzz tests

The normal test suite replays `tests/fuzz_corpus` and runs 3,000 reproducible
generated cases. A failure reports the fixed random seed and trial number; rerunning
the test reproduces it. These tests run on GCC, Clang, and MSVC without a fuzzing
runtime.

The properties check:

- Integer tensor acceptance, shape, row-major contents, and round trips for ranks 1–4,
  including empty axes, fixed/dynamic extents, wrong types, and ragged input.
  A separate breadth-first reference checks complete tensor levels independently
  of the library's validation and conversion helpers.
- Default insertion and normalization idempotence for nested tables, arrays,
  maps, and tagged schemas; input values must remain unchanged.
- Identical results and diagnostics after changing table insertion order.
- Complete, ordered error aggregation and the execution/skipping of validators.
- Self and named recursion with varying reference graphs, descendant defaults
  checked against an independent breadth-first model, and invalid descendant values.
- Required-reference and default-expansion cycles, with and without a stopping point,
  plus missing references. Recursive record and tagged bindings must round-trip
  their trees and preserve inserted discriminators.

The generator mixes known-valid inputs, mutations of valid inputs, and arbitrary
value trees. Arbitrary subtrees are bounded to 128 nodes and five container levels;
generated tensors have ranks 1–4 and extents from zero to three. Recursive trees
have at most 128 tables and six child edges per branch; generated collections have
one to five definitions. Coverage targets the format-independent validation,
conversion, and binding APIs. This adds evidence of correctness within those bounds.

For coverage-guided fuzzing, use Unix Clang with its libFuzzer and compiler-rt
runtimes installed (on Ubuntu: `clang` and `libclang-rt-dev`):

```sh
cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ \
  -DTINY_SCHEMA_BUILD_FUZZER=ON
cmake --build build-fuzz --parallel 2
ctest --test-dir build-fuzz --output-on-failure
./build-fuzz/tiny_schema_fuzz_validation build-fuzz/fuzz_corpus \
  -max_total_time=60 -max_len=512 -timeout=5 -artifact_prefix=build-fuzz/
```

The target runs the same properties with AddressSanitizer and UndefinedBehaviorSanitizer;
sanitizer failures stop execution. CMake copies the seed corpus into the build
directory, where libFuzzer saves inputs that exercise new paths. CTest runs a
bounded 1,000-run smoke test. CI additionally runs a 30-second fuzzing session and
uploads failing inputs as `fuzz-reproducers` artifacts. The fuzz target does not
require doctest and its compiler flags do not affect applications linking the library.

On a crash or property failure, replay the saved input directly:

```sh
./build-fuzz/tiny_schema_fuzz_validation build-fuzz/crash-INPUT_ID
```

The bytes encode generator choices, not TOML. After fixing a failure, add its
reproducer to `tests/fuzz_corpus` so the normal test suite also checks it. See the
[LLVM libFuzzer documentation](https://llvm.org/docs/LibFuzzer.html) for corpus
management and crash minimization.
