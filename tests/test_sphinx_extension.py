# SPDX-License-Identifier: MIT
# Copyright (c) 2027 Moritz Sallermann
"""Exercise the directive through Sphinx, without running Doxygen or C++."""

import json
from html.parser import HTMLParser
import os
from pathlib import Path
import pickle
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

from docutils import nodes
from schema_export_helpers import schema, field, array


ROOT = Path(__file__).resolve().parents[1]


class HTMLLinks(HTMLParser):
    def __init__(self, html):
        super().__init__()
        self.identifiers = []
        self.fragments = []
        self.feed(html)

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if "id" in attrs:
            self.identifiers.append(attrs["id"])
        href = attrs.get("href", "")
        if href.startswith("#") and len(href) > 1:
            self.fragments.append(href[1:])


class SphinxExtensionTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="tiny-schema-sphinx-test-")
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        self.source = self.directory / "docs"
        self.source.mkdir()
        self.write("conf.py", (
            "import sys\n"
            f"sys.path.insert(0, {str(ROOT / 'python')!r})\n"
            "extensions = ['myst_parser', 'tiny_schema_sphinx']\n"
            "source_suffix = {'.md': 'markdown', '.rst': 'restructuredtext'}\n"
            "project = 'Schema directive tests'\n"
            "html_theme = 'alabaster'\n"
        ))

    def write(self, name, text):
        path = self.source / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def export(self, value, name="schema.json"):
        return self.write(name, json.dumps(value))

    def build(self, builder="html", success=True, parallel=False):
        command = [sys.executable, "-m", "sphinx", "-b", builder, "-W", "--keep-going",
                   "-d", str(self.directory / "doctrees")]
        if parallel:
            command.extend(["-j", "2"])
        result = subprocess.run(
            [*command, str(self.source), str(self.directory / builder)],
            text=True, capture_output=True, timeout=60,
        )
        output = result.stdout + result.stderr
        if success:
            self.assertEqual(result.returncode, 0, output)
        else:
            self.assertNotEqual(result.returncode, 0, output)
        return output

    def doctree(self, name="index"):
        # These pickles are produced by our own temporary Sphinx build.
        return pickle.loads((self.directory / "doctrees" / f"{name}.doctree").read_bytes())

    def test_native_nodes_cover_export_features(self):
        tagged = {"discriminator": "kind", "alternatives": {
            "scale": schema(field("factor", "Float", default_value=1.0)),
            "identity": schema(),
        }}
        self.export(schema(
            field("scalar", {"kind": "Scalar", "kinds": ["Float", "Int", "Bool", "String"]},
                  label="Scalar <choices>", description="Searchable zephyrneedle. <script>alert(1)</script>",
                  allowed_values=[True, 1, 1.0, "1"], optional=True),
            field("number", {"kind": "Scalar", "kinds": ["Float", "Int"]},
                  min=0, min_exclusive=True, max=2.0, max_exclusive=False),
            field("enabled", "Bool", default_value=False),
            field("count", "Int", default_value=0),
            field("freeform", "Any", default_value={"key": [1, "a", False]}),
            field("nullable", "Any", default_value=None),
            field("nested_nulls", "Any", default_value={"key": [None, {"empty": None}]}),
            field("tensor", array(array({"kind": "Float"}, exact_elements=3),
                                  rectangular=True, exact_elements=2)),
            field("bounded", array({"kind": "Int"}), min_elements=1, max_elements=4,
                  array_element_field=field("", "Int", unnamed=True, min=5)),
            field("map", {"kind": "Table", "schema": schema(
                allow_extra_entries=True,
                extra_entry_field=field("", "Float", unnamed=True, min=0.0))}),
            field("object_map", {"kind": "Table", "schema": schema(
                allow_extra_entries=True,
                extra_entry_type={"kind": "Table", "schema": schema(field("value", "Int"))})}),
            field("transform", {"kind": "Table", "schema": schema(tagged=tagged)}),
            field("direct_tagged_type", {"kind": "TaggedTable", "tagged": tagged}),
        ))
        self.write("index.md", "# Test\n\n```{tiny-schema} schema.json\n:title: Accepted settings\n```\n")
        self.build()
        tree = self.doctree()
        rendered = tree.astext()
        for expected in (
            "Accepted settings", "Scalar <choices>", "Scalar<Float | Int | Bool | String>",
            "Scalar<Float | Int>", "[true, 1, 1.0, \"1\"]", "Presence: optional", "Presence: required",
            "Default: false", "Default: 0", "Default: null", 'Default: {"key": [null, {"empty": null}]}',
            "Minimum (exclusive): 0", "Maximum (inclusive): 2.0",
            "exactly 2 elements; rectangular", "exactly 3 elements", "Minimum elements: 1",
            "Maximum elements: 4", "Element constraints", "Minimum (inclusive): 5",
            "Additional entries", "Additional entry type: Table", "Table entries", "value",
            "Additional keys: rejected", "Additional keys: allowed", "Discriminator: kind",
            'kind = "scale"', 'kind = "identity"', "Default: 1.0",
        ):
            self.assertIn(expected, rendered)
        self.assertFalse(list(tree.findall(nodes.raw)))
        html = (self.directory / "html/index.html").read_text()
        self.assertIn("&lt;script&gt;", html)
        self.assertNotIn("<script>alert(1)</script>", html)
        self.assertIn("zephyrneedl", (self.directory / "html/searchindex.js").read_text())
        self.assertIn("<details>", html)
        self.assertIn("<summary>Table entries</summary>", html)
        links = HTMLLinks(html)
        self.assertEqual(len(links.identifiers), len(set(links.identifiers)))
        self.assertFalse(set(links.fragments) - set(links.identifiers))
        for asset in ("tiny-schema.css", "tiny-schema.js"):
            self.assertTrue((self.directory / "html/_static" / asset).is_file())
            self.assertIn(asset, html)

    def test_reference_scopes_and_repeated_inclusions(self):
        reference = {"kind": "Ref", "name": "Node"}
        outer = schema(field("outer_marker"), field("next", array({"kind": "Self"})))
        inner = schema(field("inner_marker"), field("next", array({"kind": "Self"})))
        document = schema(
            field("outer_ref", reference),
            field("children", array({"kind": "Self"})),
            field("inherited", {"kind": "Table", "schema": schema(field("outer_again", reference))}),
            field("nested", {"kind": "Table", "schema": schema(
                field("inner_ref", reference), definitions={"Node": inner})}),
            definitions={"Node": outer},
        )
        self.export(document)
        self.write("index.md", "# Reference scopes\n\n"
                   "```{tiny-schema} schema.json\n:name: first-schema\n```\n\n"
                   "```{tiny-schema} schema.json\n:name: second-schema\n```\n")
        self.build()
        tree = self.doctree()
        targets = {}
        for node in tree.findall(nodes.Element):
            for identifier in node["ids"]:
                self.assertNotIn(identifier, targets)
                targets[identifier] = node
        references = [r for r in tree.findall(nodes.reference) if "tiny-schema-reference" in r["classes"]]
        self.assertEqual(len(references), 12)
        for ref in references:
            self.assertIn(ref["refid"], targets)
            target = targets[ref["refid"]]
            if ref.astext() == "Ref(Node)":
                item = ref.parent
                while not isinstance(item, nodes.definition_list_item):
                    item = item.parent
                marker = "inner_marker" if item[0].astext() == "inner_ref" else "outer_marker"
                self.assertIn(marker, target.astext())
                other = "outer_marker" if marker == "inner_marker" else "inner_marker"
                self.assertNotIn(other, target.astext())
            else:
                # Self in arrays retains the containing table's scope.
                ancestor = ref.parent
                while "tiny-schema-schema" not in ancestor.get("classes", []):
                    ancestor = ancestor.parent
                self.assertIs(target, ancestor)
        first, second = list(tree.findall(nodes.section))[1:]
        for section in (first, second):
            local_ids = {i for n in section.findall(nodes.Element) for i in n["ids"]}
            self.assertTrue(all(r["refid"] in local_ids for r in section.findall(nodes.reference)))

    def test_toml_rst_cross_references_and_text_output(self):
        fixture = (ROOT / "docs/examples/data/simulation-schema.toml").read_text()
        self.write("data/schema with spaces.toml", fixture)
        self.write("guide/settings.rst", "Settings\n========\n\n"
                   ".. tiny-schema:: /data/schema with spaces.toml\n"
                   "   :title: Simulation settings\n   :name: simulation-settings\n")
        self.write("index.md", "# Application\n\nSee {ref}`simulation-settings`.\n\n"
                   "```{toctree}\nguide/settings\n```\n")
        self.build(parallel=True)
        html = (self.directory / "html/index.html").read_text()
        self.assertIn('href="guide/settings.html#simulation-settings"', html)
        self.build(builder="text")
        rendered = (self.directory / "text/guide/settings.txt").read_text()
        self.assertIn("Simulation steps", rendered)
        self.assertIn("trajectory.xyz", rendered)
        self.assertIn("Default:", rendered)

    def test_incremental_rebuild_after_export_changes(self):
        path = self.write("data/schema.toml", 'format_version = 2\nallow_extra_entries = false\n'
                          '[[fields]]\nname = "value"\nunnamed = false\noptional = false\n'
                          'description = "Before revision"\n[fields.type]\nkind = "String"\n')
        self.write("index.md", "# Settings\n\n```{tiny-schema} data/schema.toml\n```\n")
        self.build()
        path.write_text(path.read_text().replace("Before revision", "After revision"))
        # Avoid timestamp granularity races without sleeping in the test suite.
        timestamp = time.time() + 2
        os.utime(path, (timestamp, timestamp))
        self.build()
        html = (self.directory / "html/index.html").read_text()
        self.assertIn("After revision", html)
        self.assertNotIn("Before revision", html)

    def test_incremental_rebuild_after_export_helper_changes(self):
        # Isolate the extension so its helper can change without altering the installed source.
        extension = self.directory / "extension"
        shutil.copytree(ROOT / "python", extension, ignore=shutil.ignore_patterns("__pycache__"))
        conf = self.source / "conf.py"
        conf.write_text(conf.read_text().replace(str(ROOT / "python"), str(extension)))
        self.export(schema(field("value", "String")))
        self.write("index.md", "# Settings\n\n```{tiny-schema} schema.json\n```\n")
        self.build()
        helper = extension / "tiny_schema_export.py"
        # An observable helper failure proves the directive reran instead of reusing its doctree.
        helper.write_text(helper.read_text() + '\n\ndef check_schema(*args, **kwargs):\n'
                          '    raise ValueError("Updated export helper was used")\n')
        # Advance mtime beyond the completed build without depending on a filesystem timestamp tick.
        timestamp = time.time() + 2
        os.utime(helper, (timestamp, timestamp))
        output = self.build(success=False)
        self.assertIn("Updated export helper was used", output)

    def test_real_meta_schema_links_to_its_five_definitions(self):
        self.write("meta-schema.toml", (ROOT / "docs/examples/data/meta-schema.toml").read_text())
        self.write("index.md", "# Meta-schema\n\n```{tiny-schema} meta-schema.toml\n```\n")
        self.build()
        tree = self.doctree()
        definitions = [n for n in tree.findall(nodes.container)
                       if "tiny-schema-definition" in n["classes"]]
        self.assertEqual({n.parent.parent[0].astext() for n in definitions},
                         {"Definition: schema", "Definition: field", "Definition: type",
                          "Definition: tagged", "Definition: default_value"})
        targets = {i: n for n in tree.findall(nodes.Element) for i in n["ids"]}
        for ref in tree.findall(nodes.reference):
            target = targets[ref["refid"]]
            if "tiny-schema-reference" not in ref["classes"]:
                continue
            expected = "field" if ref.astext() == "Self" else ref.astext()[4:-1]
            self.assertEqual(target.parent.parent[0].astext(), "Definition: " + expected)
        rendered = tree.astext()
        for expected in ("Array<Ref(field)>", "Scalar<Float | Int>",
                         "Array<Scalar<Float | Int | Bool | String>>",
                         'kind = "Array"', 'kind = "TaggedTable"',
                         "Additional entry type: Ref(schema)", "Allowed values: [2]"):
            self.assertIn(expected, rendered)

    def test_diagnostics_name_the_file_and_invalid_member(self):
        self.write("invalid.toml", "format_version = [")
        self.export(schema(field("nested", {"kind": "Table", "schema": schema(format_version=3)})),
                    "version.json")
        self.export(schema(field("bad", {"kind": "Scalar", "kinds": ["Table"]})), "kinds.json")
        self.export(schema(field("bad", {"kind": "Ref", "name": "Missing"})), "reference.json")
        self.export(schema(field("bad", "Int", optional="false")), "structure.json")
        self.write("index.md", "# Invalid inputs\n\n" + "\n\n".join(
            f"```{{tiny-schema}} {name}\n```" for name in (
                "missing.toml", "invalid.toml", "version.json", "kinds.json", "reference.json", "structure.json")))
        output = self.build(success=False)
        for expected in (
            "index.md:", "tiny-schema: missing.toml:", "tiny-schema: invalid.toml:",
            "$.fields[0].type.schema.format_version: unsupported version 3",
            "$.fields[0].type.kinds: expected a nonempty list of scalar kinds",
            "$.fields[0].type.name: unknown definition 'Missing'",
            "$.fields[0].optional: expected bool",
        ):
            self.assertIn(expected, output)


if __name__ == "__main__":
    unittest.main()
