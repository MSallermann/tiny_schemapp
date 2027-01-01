"""Build the manual and C++ reference together with Sphinx and Doxygen."""

from pathlib import Path
import subprocess
import sys

from sphinx.errors import ConfigError


DOCS = Path(__file__).resolve().parent
ROOT = DOCS.parent
sys.path.insert(0, str(ROOT / "python"))

project = "tiny_schema++"
author = "Moritz Sallermann"
copyright = "2026, Moritz Sallermann"

extensions = ["myst_parser", "breathe", "sphinx.ext.githubpages", "tiny_schema_sphinx"]
source_suffix = {".md": "markdown"}
exclude_patterns = ["_build"]
myst_heading_anchors = 4
highlight_language = "cpp"

html_theme = "furo"
html_title = "tiny_schema++"

breathe_default_project = "tiny_schema"
breathe_domain_by_extension = {"hpp": "cpp"}


def build_doxygen(app):
    """Keep generated XML in the build tree, independently of the working directory."""
    output = Path(app.doctreedir).resolve() / "doxygen"
    output.mkdir(parents=True, exist_ok=True)
    configuration = (DOCS / "Doxyfile").read_text(encoding="utf-8")
    configuration += f'\nINPUT = "{ROOT / "include" / "tiny_schema++"}"\n'
    configuration += f'OUTPUT_DIRECTORY = "{output}"\n'
    try:
        subprocess.run(
            ["doxygen", "-"], input=configuration, text=True, cwd=ROOT, check=True
        )
    except FileNotFoundError as error:
        raise ConfigError("Doxygen is required; see docs/development.md.") from error
    except subprocess.CalledProcessError as error:
        raise ConfigError("Doxygen failed; see its diagnostics above.") from error
    app.config.breathe_projects = {"tiny_schema": str(output / "xml")}


def setup(app):
    app.connect("builder-inited", build_doxygen)
