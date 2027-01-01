# SPDX-License-Identifier: MIT
# Copyright (c) 2027 Moritz Sallermann
"""Render tiny_schema++ exports with native Sphinx nodes (Python 3.11+).

Add this directory to sys.path in conf.py and enable ``tiny_schema_sphinx``.
The ``tiny-schema`` directive accepts an exported TOML or JSON file, with
optional ``title`` and ``name`` options. No C++ code runs during rendering.
"""

from __future__ import annotations

import json
from pathlib import Path
import tomllib

from docutils import nodes
from docutils.parsers.rst import directives
from sphinx.util.docutils import SphinxDirective


# Retain the module so incremental builds can track its source file as a dependency.
import tiny_schema_export
from tiny_schema_export import check_schema, decode_default


def _format_value(value):
    # JSON notation distinguishes strings, booleans, integers, and floating values.
    return json.dumps(value, ensure_ascii=False, sort_keys=True)


def _literal(text):
    return nodes.literal("", text)


def _property(label, *content, classes=()):
    return nodes.paragraph("", "", nodes.strong("", label + ": "), *content,
                           classes=["tiny-schema-property", *classes])


def _disclosure(title, content):
    # Keep the stored doctree portable. The HTML build turns this definition
    # list into a disclosure; other writers retain its full expanded content.
    term = nodes.term("", "", title if isinstance(title, nodes.Node) else nodes.Text(title))
    return nodes.definition_list("", nodes.definition_list_item(
        "", term, nodes.definition("", content)), classes=["details", "tiny-schema-disclosure"])


class _Renderer:
    """References link to preallocated targets; they never expand their schemas."""

    def __init__(self, directive):
        self.directive = directive

    def _anchor(self, node, suggested=None):
        self.directive.set_source_info(node)
        document = self.directive.state.document
        if suggested and not node["ids"]:
            base = nodes.make_id(suggested) or "tiny-schema"
            identifier = base
            suffix = 2
            while identifier in document.ids:
                identifier = f"{base}-{suffix}"
                suffix += 1
            node["ids"].append(identifier)
        return document.set_id(node, suggested_prefix="tiny-schema")

    def _navigation(self, label, entries):
        navigation = nodes.container(classes=["tiny-schema-navigation"])
        navigation += nodes.paragraph("", "", nodes.strong("", label + ":"))
        links = nodes.bullet_list()
        for title, identifier in entries:
            links += nodes.list_item("", nodes.paragraph("", "", nodes.reference(
                "", "", _literal(title), refid=identifier)))
        navigation += links
        return navigation

    def schema(self, schema, target, definitions):
        schema_id = self._anchor(target)
        target["classes"].append("tiny-schema-schema")
        local = schema.get("definitions", {})
        definition_nodes = {}
        if local:
            # A local Definitions collection replaces the inherited namespace.
            definitions = {}
            for name in sorted(local):
                child = nodes.container(classes=["tiny-schema-definition"])
                definitions[name] = self._anchor(child, f"{schema_id}-definition-{name}")
                definition_nodes[name] = child

        overview = nodes.container(classes=["tiny-schema-overview"])
        count = len(schema["fields"])
        overview += nodes.paragraph("", f"{count} field" + ("" if count == 1 else "s"))
        allows_extra = schema["allow_extra_entries"]
        overview += _property("Additional keys", nodes.Text("allowed" if allows_extra else "rejected"))
        target += overview

        toolbar = nodes.container(classes=["tiny-schema-toolbar"])
        if local:
            toolbar += self._navigation("Definitions", definitions.items())
        fields = nodes.definition_list(classes=["tiny-schema-fields"])
        field_links = []
        for field in schema["fields"]:
            item = self.field(field, definitions, schema_id)
            fields += item
            field_links.append((field["name"], item[0]["ids"][0]))
        if field_links:
            toolbar += self._navigation("Fields", field_links)
        target += toolbar
        if fields.children:
            target += fields
        if "tagged" in schema:
            target += self.tagged(schema["tagged"], definitions, schema_id)

        if allows_extra:
            if "extra_entry_field" in schema:
                target += nodes.definition_list("", self.field(
                    schema["extra_entry_field"], definitions, schema_id, "Additional entries"),
                    classes=["tiny-schema-fields"])
            elif "extra_entry_type" in schema:
                extra = schema["extra_entry_type"]
                target += _property("Additional entry type", *self.type(extra, definitions, schema_id))
                target.extend(self.type_details(extra, definitions, schema_id + "-extra"))

        if local:
            target += nodes.rubric("", "Named definitions")
            for name, child in definition_nodes.items():
                self.schema(local[name], child, definitions)
                target += _disclosure("Definition: " + name, child)
        return target

    def field(self, field, definitions, schema_id, title=None):
        term = nodes.term()
        body = nodes.definition()
        item = nodes.definition_list_item("", term, body)
        field_id = self._anchor(term, f"{schema_id}-field-{field['name'] or title or 'element'}")
        heading = nodes.inline(classes=["tiny-schema-field-heading"])
        if title or field["unnamed"]:
            heading += nodes.strong("", title or field.get("label") or "Element constraints")
        elif field.get("label"):
            heading += nodes.strong("", field["label"])
            heading += nodes.Text(" ")
            heading += nodes.inline("", "", _literal(field["name"]), classes=["tiny-schema-key"])
        else:
            heading += _literal(field["name"])
        term += nodes.reference("", "", heading, refid=field_id,
                                reftitle="Link to this field", classes=["tiny-schema-field-link"])
        if field.get("description"):
            body += nodes.paragraph("", field["description"], classes=["tiny-schema-description"])
        body += _property("Type", *self.type(field["type"], definitions, schema_id),
                          classes=["tiny-schema-type"])
        if not field["unnamed"]:
            presence = ("has default" if "default_value" in field else
                        "optional" if field["optional"] else "required")
            body += _property("Presence", nodes.Text(presence), classes=["tiny-schema-presence"])
        if "default_value" in field:
            body += _property("Default", _literal(_format_value(decode_default(field["default_value"]))))
        constraints = nodes.bullet_list(classes=["tiny-schema-constraints"])
        for key, label in (("min", "Minimum"), ("max", "Maximum"),
                           ("min_elements", "Minimum elements"), ("max_elements", "Maximum elements"),
                           ("allowed_values", "Allowed values")):
            if key in field:
                if key in ("min", "max"):
                    label += " (exclusive)" if field.get(key + "_exclusive", False) else " (inclusive)"
                constraints += nodes.list_item("", _property(label, _literal(_format_value(field[key]))))
        if constraints.children:
            body += constraints
        if "array_element_field" in field:
            body += _disclosure("Element constraints", nodes.definition_list("", self.field(
                field["array_element_field"], definitions, schema_id, "Each element"),
                classes=["tiny-schema-fields"]))
        else:
            body.extend(self.type_details(field["type"], definitions, field_id))
        return item

    def type(self, value, definitions, schema_id):
        return [nodes.literal("", "", *self._type_contents(value, definitions, schema_id))]

    def _type_contents(self, value, definitions, schema_id):
        kind = value["kind"]
        if kind == "Ref":
            name = value["name"]
            return [nodes.reference("", f"Ref({name})", refid=definitions[name],
                                    classes=["tiny-schema-reference"])]
        if kind == "Self":
            return [nodes.reference("", "Self", refid=schema_id, classes=["tiny-schema-reference"])]
        if kind == "Scalar":
            return [nodes.Text("Scalar<" + " | ".join(value["kinds"]) + ">")]
        if kind == "Array":
            result = [nodes.Text("Array<"),
                      *self._type_contents(value["element_type"], definitions, schema_id), nodes.Text(">")]
            details = []
            if "exact_elements" in value:
                details.append(f"exactly {value['exact_elements']} elements")
            if value["rectangular"]:
                details.append("rectangular")
            if details:
                result.append(nodes.Text(" (" + "; ".join(details) + ")"))
            return result
        return [nodes.Text(kind)]

    def type_details(self, value, definitions, prefix):
        kind = value["kind"]
        if kind == "Table":
            child = nodes.container(classes=["tiny-schema-table"])
            self._anchor(child, prefix + "-table")
            return [_disclosure("Table entries", self.schema(value["schema"], child, definitions))]
        if kind == "TaggedTable":
            return [self.tagged(value["tagged"], definitions, prefix)]
        if kind == "Array":
            return self.type_details(value["element_type"], definitions, prefix + "-element")
        return []

    def tagged(self, tagged, definitions, prefix):
        result = nodes.container(classes=["tiny-schema-tagged"])
        result += _property("Discriminator", _literal(tagged["discriminator"]))
        alternatives = []
        for tag, schema in sorted(tagged["alternatives"].items()):
            child = nodes.container(classes=["tiny-schema-alternative"])
            self._anchor(child, f"{prefix}-alternative-{tag}")
            self.schema(schema, child, definitions)
            alternatives.append((tag, child))
        if alternatives:
            result += self._navigation("Alternatives", ((tag, child["ids"][0]) for tag, child in alternatives))
        for tag, child in alternatives:
            result += _disclosure(_literal(f"{tagged['discriminator']} = {_format_value(tag)}"), child)
        return result


class TinySchemaDirective(SphinxDirective):
    """Include a schema export relative to this document (or / for source root)."""

    required_arguments = 1
    final_argument_whitespace = True
    has_content = False
    option_spec = {"title": directives.unchanged_required, "name": directives.unchanged_required}

    def run(self):
        _, filename = self.env.relfn2path(self.arguments[0])
        self.env.note_dependency(filename)
        # Also refresh cached doctrees when developing a vendored extension.
        self.env.note_dependency(__file__)
        # Validation and decoding changes must invalidate pages even if their schema is unchanged.
        self.env.note_dependency(tiny_schema_export.__file__)
        path = Path(filename)
        try:
            source = path.read_text(encoding="utf-8")
            if path.suffix.lower() == ".json":
                schema = json.loads(source)
            else:
                schema = tomllib.loads(source)
            check_schema(schema)
            result = nodes.section(classes=["tiny-schema"])
            result += nodes.title("", self.options.get("title", "Configuration reference"))
            self.add_name(result)
            renderer = _Renderer(self)
            renderer._anchor(result, "tiny-schema")
            return [renderer.schema(schema, result, {})]
        except (OSError, UnicodeError, ValueError, TypeError, RecursionError) as error:
            raise self.error(f"tiny-schema: {self.arguments[0]}: {error}") from error


class _Details(nodes.container):
    """HTML-only disclosure, introduced after Sphinx resolves the doctree."""


class _Summary(nodes.TextElement):
    """The keyboard-accessible heading of an HTML disclosure."""


def _visit_details(translator, node):
    translator.body.append(translator.starttag(node, "details"))


def _depart_details(translator, node):
    translator.body.append("</details>\n")


def _visit_summary(translator, node):
    translator.body.append(translator.starttag(node, "summary", ""))


def _depart_summary(translator, node):
    translator.body.append("</summary>\n")


def _prepare_html(app, doctree, docname):
    if app.builder.format != "html":
        return
    # Sphinx overrides Docutils' term/definition visitors, so its HTML writer
    # does not support the native `details` class consistently. Convert only
    # our disclosures, leaving every other definition list alone.
    for node in list(doctree.findall(nodes.definition_list)):
        if "tiny-schema-disclosure" not in node["classes"]:
            continue
        term, definition = node[0].children
        summary = _Summary("", "", *term.children)
        body = nodes.container("", *definition.children, classes=["tiny-schema-disclosure-body"])
        node.replace_self(nodes.container("", _Details("", summary, body),
                                          classes=["tiny-schema-disclosure"]))


def _add_assets(app, config):
    assets = str(Path(__file__).with_name("tiny_schema_sphinx_assets"))
    config.html_static_path = [*config.html_static_path, assets]


def setup(app):
    app.connect("config-inited", _add_assets)
    app.connect("doctree-resolved", _prepare_html)
    app.add_node(_Details, html=(_visit_details, _depart_details))
    app.add_node(_Summary, html=(_visit_summary, _depart_summary))
    app.add_css_file("tiny-schema.css")
    app.add_js_file("tiny-schema.js", loading_method="defer")
    app.add_directive("tiny-schema", TinySchemaDirective)
    return {"version": "0.2", "env_version": 3, "parallel_read_safe": True, "parallel_write_safe": True}
