# SPDX-License-Identifier: MIT
"""Exercise the standalone renderer without requiring Sphinx or a browser."""

import html
from html.parser import HTMLParser
import importlib.util
import json
from pathlib import Path
import unittest

from schema_export_helpers import schema, field, array


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("render_schema", ROOT / "scripts/render_schema.py")
renderer = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(renderer)


class Sections(HTMLParser):
    def __init__(self, source):
        super().__init__()
        self.stack = []
        self.text = {}
        self.links = []
        self.ids = []
        self.feed(source)

    def current(self):
        return next((identifier for identifier in reversed(self.stack) if identifier), None)

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if "id" in attrs:
            self.ids.append(attrs["id"])
        if tag == "section":
            self.stack.append(attrs.get("id"))
        if tag == "a" and attrs.get("href", "").startswith("#"):
            self.links.append((self.current(), attrs["href"][1:]))

    def handle_endtag(self, tag):
        if tag == "section":
            self.stack.pop()

    def handle_data(self, data):
        identifier = self.current()
        if identifier:
            self.text[identifier] = self.text.get(identifier, "") + data


class StandaloneRendererTest(unittest.TestCase):
    def test_extra_entry_field_overrides_type_including_nested_details(self):
        # A stale type may describe a whole subtree; neither its heading nor details are active.
        inactive_type = {"kind": "Table", "schema": schema(field("inactive_marker"))}
        document = schema(allow_extra_entries=True, extra_entry_type=inactive_type,
                          extra_entry_field=field("", "Float", unnamed=True, min=0))
        page = renderer.document_html(document, "Reference")
        self.assertIn("Extra-entry field:", page)
        self.assertNotIn("Extra-entry type:", page)
        self.assertNotIn("inactive_marker", page)
        del document["extra_entry_field"]
        page = renderer.document_html(document, "Reference")
        self.assertIn("Extra-entry type:", page)
        self.assertIn("inactive_marker", page)

    def test_scalar_default_payload_contract_matches_the_cpp_meta_schema(self):
        # The structural tag disallows null/containers, while nonfinite floats remain scalars.
        for value in (None, [], {}):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "value: expected"):
                renderer.decode_default({"kind": "Scalar", "value": value})
        for value in ("text", True, 1, 1.5, float("inf"), float("-inf"), float("nan")):
            with self.subTest(value=value):
                self.assertIs(renderer.decode_default({"kind": "Scalar", "value": value}), value)

    def test_field_headings_escape_labels_and_names(self):
        for options in ({"label": '<b id="injected">label</b>'}, {}):
            with self.subTest(options=options):
                name = '<script id="injected">name</script>'
                page = renderer.document_html(schema(field(name, **options)), "Reference")
                self.assertIn(html.escape(options.get("label", name)), page)
                self.assertNotIn('<b id="injected">', page)
                self.assertNotIn('<script id="injected">', page)

    def test_nested_namespaces_and_inherited_references_have_distinct_targets(self):
        name = "Node &/"
        reference = {"kind": "Ref", "name": name}
        nested = schema(
            field("inner_ref", reference),
            field("child", {"kind": "Table", "schema": schema(field("inherited_ref", reference))}),
            definitions={name: schema(field("inner_marker"))})
        document = schema(
            field("outer_ref", reference),
            field("nested", {"kind": "Table", "schema": nested}),
            field("again", {"kind": "Table", "schema": nested}),
            field("children", array({"kind": "Self"})),
            definitions={name: schema(field("outer_marker"))})
        sections = Sections(renderer.document_html(document, "Reference"))
        self.assertEqual(len(sections.ids), len(set(sections.ids)))
        expected = {"outer_ref": "outer_marker", "inner_ref": "inner_marker",
                    "inherited_ref": "inner_marker"}
        observed = set()
        for owner, target in sections.links:
            self.assertIn(target, sections.ids)
            if target == owner:  # Self keeps its containing schema as the target.
                self.assertIn("children", sections.text[owner])
                continue
            for key, marker in expected.items():
                if key in sections.text[owner]:
                    self.assertIn(marker, sections.text[target])
                    observed.add(key)
        self.assertEqual(observed, set(expected))

    def test_map_values_render_nested_tables_arrays_and_tagged_payloads(self):
        variants = [
            {"kind": "Table", "schema": schema(field("item_only", "Int"))},
            array({"kind": "Table", "schema": schema(field("item_only", "Int"))}),
            {"kind": "TaggedTable", "tagged": {"discriminator": "kind", "alternatives": {
                "record": schema(field("item_only", "Int"))}}},
        ]
        for entry_type in variants:
            with self.subTest(entry_type=entry_type):
                document = schema(field("items", {"kind": "Table", "schema": schema(
                    allow_extra_entries=True, extra_entry_type=entry_type)}))
                self.assertIn("item_only", renderer.document_html(document, "Reference"))

    def test_encoded_defaults_render_as_values_with_nulls(self):
        for value in (None, {"key": [None, {"empty": None}], "kind": "Null"}, [], {}, False, 0):
            with self.subTest(value=value):
                page = renderer.document_html(schema(field("value", "Any", default_value=value)),
                                              "Reference")
                self.assertIn(html.escape(json.dumps(value, ensure_ascii=False, sort_keys=True)), page)

    def test_invalid_export_and_default_versions_report_locations(self):
        with self.assertRaisesRegex(ValueError, "unsupported version 1; expected 2"):
            renderer.document_html(schema(format_version=1), "Reference")
        broken = field("broken", "Any")
        broken["default_value"] = {"kind": "Array", "items": [{"kind": "Scalar"}]}
        with self.assertRaisesRegex(ValueError, r"fields\[0\].default_value.items\[0\].value"):
            renderer.document_html(schema(broken), "Reference")


if __name__ == "__main__":
    unittest.main()
