#!/usr/bin/env python3
"""Render a tiny_schema++ exported schema as a standalone HTML document.

The input is normally a TOML file written from ``export_schema(schema)``. JSON
is accepted as well, which is convenient when an export is produced by another
tool. No JavaScript or external assets are needed; the generated file can be
opened directly from disk.

Examples:

    python scripts/render_schema.py schema.toml
    python scripts/render_schema.py schema.toml --output schema.html
"""

from __future__ import annotations

import argparse
import html
import json
import sys
from pathlib import Path
from typing import Any, Mapping

# The CLI and Sphinx extension share the export contract; neither needs a C++ runtime.
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "python"))
from tiny_schema_export import check_schema, decode_default


try:
    import tomllib
except ModuleNotFoundError:  # pragma: no cover - only relevant to Python < 3.11
    tomllib = None  # type: ignore[assignment]


Value = Any


def esc(value: Value) -> str:
    """Escape text for HTML while keeping quotes safe in attributes."""

    return html.escape(str(value), quote=True)


def format_value(value: Value) -> str:
    """Format an exported default or constraint value compactly."""

    if isinstance(value, bool):
        return "true" if value else "false"
    if value is None:
        return "null"
    if isinstance(value, (dict, list)):
        return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(", ", ": "))
    if isinstance(value, str):
        return json.dumps(value, ensure_ascii=False)
    return str(value)


def get_text(mapping: Mapping[str, Value], key: str, fallback: str = "") -> str:
    value = mapping.get(key, fallback)
    return str(value) if value is not None else fallback


class Renderer:
    """Turn an exported schema mapping into HTML fragments."""

    def __init__(self, document: Mapping[str, Value]):
        self.document = document
        self.next_id = 0

    def new_id(self, prefix: str = "schema") -> str:
        self.next_id += 1
        return f"{prefix}-{self.next_id}"

    def render_type(self, type_data: Value, definitions: Mapping[str, str],
                    schema_id: str, depth: int = 0) -> str:
        if not isinstance(type_data, Mapping):
            return '<span class="invalid">invalid type</span>'

        kind = get_text(type_data, "kind", "?")
        if kind == "Scalar":
            kinds = type_data.get("kinds", [])
            if isinstance(kinds, list) and kinds:
                return "Scalar &lt;" + ", ".join(esc(item) for item in kinds) + "&gt;"
            return "Scalar"
        if kind == "Ref":
            name = get_text(type_data, "name", "?")
            target = definitions.get(name, "")
            label = f"Ref({esc(name)})"
            return f'<a href="#{target}">{label}</a>' if target else label
        if kind == "Self":
            return f'<a class="reference self" href="#{schema_id}">Self</a>'
        if kind == "Array":
            element = self.render_type(type_data.get("element_type"), definitions, schema_id, depth + 1)
            qualifiers: list[str] = []
            if type_data.get("rectangular"):
                qualifiers.append("rectangular")
            if "exact_elements" in type_data:
                qualifiers.append(f"exactly {esc(type_data['exact_elements'])} elements")
            suffix = f" <small>({'; '.join(qualifiers)})</small>" if qualifiers else ""
            return f"Array&lt;{element}&gt;{suffix}"
        if kind == "Table":
            return "Table"
        if kind == "TaggedTable":
            tagged = type_data.get("tagged")
            discriminator = (
                get_text(tagged, "discriminator")
                if isinstance(tagged, Mapping)
                else ""
            )
            return f"Tagged table <small>(discriminator: {esc(discriminator)})</small>"
        return esc(kind)

    def render_type_details(self, type_data: Value, definitions: Mapping[str, str],
                            schema_id: str, depth: int = 0) -> str:
        """Render expandable schema content carried by a type descriptor."""

        if depth > 30 or not isinstance(type_data, Mapping):
            return ""
        kind = get_text(type_data, "kind")
        if kind == "Table" and "schema" in type_data:
            return (
                '<details class="nested"><summary>Table schema</summary>'
                + self.render_schema(type_data["schema"], "Nested table", definitions=definitions)
                + "</details>"
            )
        if kind == "TaggedTable" and "tagged" in type_data:
            return self.render_tagged(type_data["tagged"], "Tagged table alternatives", definitions)
        if kind == "Array" and "element_type" in type_data:
            nested = self.render_type_details(type_data["element_type"], definitions, schema_id, depth + 1)
            if nested:
                return '<details class="nested"><summary>Array element type</summary>' + nested + "</details>"
        return ""

    def render_constraints(self, field: Mapping[str, Value]) -> str:
        constraints: list[str] = []
        if field.get("optional"):
            constraints.append("optional")
        if "min" in field:
            constraints.append(("&gt;" if field.get("min_exclusive") else "≥") + " " + esc(field["min"]))
        if "max" in field:
            constraints.append(("&lt;" if field.get("max_exclusive") else "≤") + " " + esc(field["max"]))
        if "min_elements" in field:
            constraints.append(f"at least {esc(field['min_elements'])} elements")
        if "max_elements" in field:
            constraints.append(f"at most {esc(field['max_elements'])} elements")
        allowed = field.get("allowed_values")
        if isinstance(allowed, list):
            constraints.append("allowed: " + ", ".join(esc(format_value(item)) for item in allowed))
        if not constraints:
            return ""
        return '<ul class="constraints">' + "".join(f"<li>{item}</li>" for item in constraints) + "</ul>"

    def render_schema(self, schema: Value, title: str, schema_id: str | None = None,
                      definitions: Mapping[str, str] | None = None) -> str:
        if not isinstance(schema, Mapping):
            return '<section class="schema invalid"><p>Invalid schema value.</p></section>'

        schema_id = schema_id or self.new_id()
        identifier = f' id="{esc(schema_id)}"'
        definitions = definitions or {}
        local = schema.get("definitions", {})
        if local:
            # A local collection replaces its inherited namespace. Allocate every
            # target first, so forward and mutually recursive references are links.
            definitions = {name: self.new_id("definition") for name in sorted(local)}
        version = schema.get("format_version", "?")
        allow_extra = "yes" if schema.get("allow_extra_entries") else "no"
        parts = [
            f'<section class="schema"{identifier}>',
            '<div class="schema-heading">',
            f"<h2>{esc(title)}</h2>",
            f'<span class="badge">format {esc(version)}</span>',
            f'<span class="badge">extra entries: {allow_extra}</span>',
            "</div>",
        ]

        fields = schema.get("fields", [])
        if isinstance(fields, list):
            parts.append(f'<div class="field-count">{len(fields)} field(s)</div>')
            parts.append('<div class="fields">')
            for index, field in enumerate(fields):
                parts.append(self.render_field(field, index, definitions, schema_id))
            parts.append("</div>")
        else:
            parts.append('<p class="invalid">The schema has no valid fields array.</p>')

        if "tagged" in schema:
            parts.append(self.render_tagged(schema["tagged"], "Tagged alternatives", definitions))
        # A field rule overrides the type rule, just as in C++ validation and the Sphinx renderer.
        if "extra_entry_field" in schema:
            parts.append('<div class="schema-note"><strong>Extra-entry field:</strong></div>')
            parts.append(self.render_field(schema["extra_entry_field"], 0, definitions, schema_id,
                                           compact=True))
        elif "extra_entry_type" in schema:
            parts.append(
                '<div class="schema-note"><strong>Extra-entry type:</strong> '
                + self.render_type(schema["extra_entry_type"], definitions, schema_id)
                + "</div>"
            )
            parts.append(self.render_type_details(schema["extra_entry_type"], definitions, schema_id))

        if local:
            parts.append('<section class="definitions"><h2>Named definitions</h2>')
            for name in sorted(local):
                parts.append(self.render_schema(local[name], name, definitions[name], definitions))
            parts.append("</section>")

        parts.append("</section>")
        return "".join(parts)

    def render_field(self, field: Value, index: int, definitions: Mapping[str, str],
                     schema_id: str, compact: bool = False) -> str:
        if not isinstance(field, Mapping):
            return '<article class="field invalid">Invalid field declaration.</article>'

        name = get_text(field, "name", f"field {index + 1}")
        label = get_text(field, "label")
        display_name = esc(label or name)
        if field.get("unnamed"):
            display_name += " <small>(unnamed)</small>"
        description = get_text(field, "description")
        details: list[str] = [
            '<article class="field">',
            f'<div class="field-heading"><h3>{display_name}</h3>',
            f'<code>{esc(name)}</code></div>',
        ]
        if description:
            details.append(f'<p class="description">{esc(description)}</p>')
        field_type = field.get("type")
        details.append(f'<div class="type"><strong>Type:</strong> '
                       f'{self.render_type(field_type, definitions, schema_id)}</div>')
        type_details = self.render_type_details(field_type, definitions, schema_id)
        if type_details:
            details.append(type_details)
        constraints = self.render_constraints(field)
        if constraints:
            details.append(constraints)
        if "default_value" in field:
            details.append(
                '<div class="default"><strong>Default:</strong> '
                f'<code>{esc(format_value(decode_default(field["default_value"])))}</code></div>'
            )
        if "array_element_field" in field:
            details.append(
                '<details class="nested"><summary>Array element field</summary>'
                + self.render_field(field["array_element_field"], 0, definitions, schema_id, compact=True)
                + "</details>"
            )
        details.append("</article>")
        result = "".join(details)
        return result if not compact else '<div class="compact-field">' + result + "</div>"

    def render_tagged(self, tagged: Value, title: str, definitions: Mapping[str, str]) -> str:
        if not isinstance(tagged, Mapping):
            return '<div class="invalid">Invalid tagged schema.</div>'
        discriminator = get_text(tagged, "discriminator", "?")
        alternatives = tagged.get("alternatives", {})
        parts = [
            '<details class="tagged">',
            f"<summary>{esc(title)} (discriminator: <code>{esc(discriminator)}</code>)</summary>",
        ]
        if isinstance(alternatives, Mapping):
            for name, schema in alternatives.items():
                parts.append(self.render_schema(schema, str(name), definitions=definitions))
        else:
            parts.append('<p class="invalid">No alternatives map.</p>')
        parts.append("</details>")
        return "".join(parts)

    def render(self, title: str) -> str:
        return self.render_schema(self.document, title)


def load_document(path: Path) -> Mapping[str, Value]:
    raw = sys.stdin.buffer.read() if str(path) == "-" else path.read_bytes()
    stripped = raw.lstrip()
    try:
        if path.suffix.lower() == ".json" or stripped.startswith((b"{", b"[")):
            document = json.loads(raw.decode("utf-8"))
        else:
            if tomllib is None:
                raise RuntimeError("TOML input requires Python 3.11 or newer")
            document = tomllib.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError, RuntimeError) as error:
        raise ValueError(f"cannot parse {path}: {error}") from error
    if not isinstance(document, Mapping):
        raise ValueError(f"{path} must contain an exported schema table")
    return document


def document_html(document: Mapping[str, Value], title: str) -> str:
    check_schema(document)
    renderer = Renderer(document)
    body = renderer.render(title)
    return f"""<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>{esc(title)}</title>
  <style>
    :root {{ --bg: #f3f4f6; --card: #ffffff; --text: #20252b; --muted: #5e6873;
      --line: #cbd1d8; --accent: #155e91; --code: #eef1f4; }}
    * {{ box-sizing: border-box; }}
    body {{ margin: 0; padding: 1.25rem; background: var(--bg); color: var(--text);
      font: 14px/1.35 ui-sans-serif, system-ui, sans-serif; }}
    main {{ max-width: 1120px; margin: auto; }}
    h1 {{ margin: 0 0 1rem; padding-bottom: .45rem; border-bottom: 2px solid var(--text);
      font-size: 1.45rem; font-weight: 600; }}
    h2 {{ margin: 0; font-size: 1.1rem; font-weight: 600; }}
    h3 {{ margin: 0; font-size: .95rem; font-weight: 600; }}
    code {{ background: var(--code); padding: .05rem .25rem; font: .9em ui-monospace,
      SFMono-Regular, Menlo, monospace; }}
    .schema {{ background: var(--card); border: 1px solid var(--line); padding: .7rem .8rem;
      margin: .75rem 0; }}
    .schema-heading {{ display: flex; align-items: baseline; gap: .5rem; flex-wrap: wrap;
      border-bottom: 1px solid var(--line); padding-bottom: .45rem; }}
    .badge {{ color: var(--muted); border: 1px solid var(--line); padding: .05rem .35rem;
      font-size: .75rem; }}
    .field-count, .schema-note {{ color: var(--muted); margin-top: .45rem; font-size: .85rem; }}
    .fields {{ margin-top: .35rem; }}
    .field {{ display: grid; grid-template-columns: minmax(11rem, .7fr) minmax(0, 1.3fr);
      column-gap: 1rem; row-gap: .2rem; border-top: 1px solid var(--line); padding: .5rem .25rem; }}
    .field-heading {{ grid-column: 1; }}
    .field-heading code {{ display: block; width: fit-content; margin-top: .15rem; color: var(--muted);
      background: transparent; padding: 0; font-size: .82rem; }}
    .description, .type, .default, .constraints, .field > .nested, .field > .tagged {{
      grid-column: 2; }}
    .description {{ margin: 0; color: var(--muted); }}
    .type, .default {{ margin: 0; }}
    .default code {{ overflow-wrap: anywhere; }}
    .constraints {{ color: var(--muted); margin: 0; padding-left: 1rem; }}
    .reference, a {{ color: var(--accent); }}
    a {{ text-decoration: none; }}
    a:hover {{ text-decoration: underline; }}
    .nested, .tagged {{ margin-top: .45rem; border-top: 1px solid var(--line); padding-top: .4rem; }}
    summary {{ cursor: pointer; color: var(--accent); font-weight: 600; }}
    .nested .field {{ margin-bottom: 0; }}
    .compact-field .field {{ border: 0; padding: .35rem 0 0; }}
    .definitions {{ margin-top: 1.5rem; }}
    .definitions > h2 {{ margin-bottom: .35rem; }}
    .invalid {{ color: #b42318; }}
    small {{ color: var(--muted); font-weight: normal; }}
    @media (max-width: 700px) {{ .field {{ grid-template-columns: 1fr; }}
      .description, .type, .default, .constraints, .field > .nested, .field > .tagged {{ grid-column: 1; }} }}
    @media print {{ body {{ padding: 0; background: white; }} .schema {{ break-inside: avoid; }}
      a {{ color: inherit; text-decoration: none; }} }}
  </style>
</head>
<body><main><h1>{esc(title)}</h1>{body}</main></body>
</html>
"""


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, help="exported schema TOML or JSON file, or '-' for stdin")
    parser.add_argument("-o", "--output", type=Path, help="HTML output path (default: input with .html suffix)")
    parser.add_argument("--title", help="document title (default: input filename)")
    args = parser.parse_args(argv)

    try:
        document = load_document(args.input)
        title = args.title or ("Exported schema" if str(args.input) == "-" else args.input.stem)
        rendered = document_html(document, title)
        output = args.output
        if output is None:
            output = Path("schema.html") if str(args.input) == "-" else args.input.with_suffix(".html")
        output.write_text(rendered, encoding="utf-8")
    except (OSError, ValueError) as error:
        parser.error(str(error))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
