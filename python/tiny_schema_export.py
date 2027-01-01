# SPDX-License-Identifier: MIT
# Copyright (c) 2027 Moritz Sallermann
"""Dependency-free checks and default decoding for schema export format version 2."""

FORMAT_VERSION = 2
SCALAR_KINDS = {"Float", "Int", "Bool", "String"}


def _member(value, key, expected, location, *, optional=False):
    """Check exact types: in particular, bool is not an exported integer."""
    if optional and key not in value:
        return None
    types = expected if isinstance(expected, tuple) else (expected,)
    if key not in value or type(value[key]) not in types:
        names = " or ".join(t.__name__ for t in types)
        raise ValueError(f"{location}.{key}: expected {names}")
    return value[key]


def check_schema(schema, location="$", definitions=frozenset()):
    """Check export structure and reference scopes before either renderer uses it."""
    if type(schema) is not dict:
        raise ValueError(f"{location}: expected a schema table")
    version = _member(schema, "format_version", int, location)
    if version != FORMAT_VERSION:
        raise ValueError(f"{location}.format_version: unsupported version {version}; "
                         f"expected {FORMAT_VERSION}")
    fields = _member(schema, "fields", list, location)
    _member(schema, "allow_extra_entries", bool, location)
    local = _member(schema, "definitions", dict, location, optional=True)
    if local:
        definitions = frozenset(local)
    for i, field in enumerate(fields):
        _check_field(field, f"{location}.fields[{i}]", definitions)
    if "tagged" in schema:
        _check_tagged(schema["tagged"], f"{location}.tagged", definitions)
    if "extra_entry_type" in schema:
        _check_type(schema["extra_entry_type"], f"{location}.extra_entry_type", definitions)
    if "extra_entry_field" in schema:
        _check_field(schema["extra_entry_field"], f"{location}.extra_entry_field", definitions)
    for name, child in (local or {}).items():
        check_schema(child, f"{location}.definitions[{name!r}]", definitions)


def _check_field(field, location, definitions):
    if type(field) is not dict:
        raise ValueError(f"{location}: expected a field table")
    _member(field, "name", str, location)
    if "default_value" in field:
        decode_default(field["default_value"], f"{location}.default_value")
    for key in ("unnamed", "optional"):
        _member(field, key, bool, location)
    for key in ("label", "description"):
        _member(field, key, str, location, optional=True)
    for key in ("min", "max"):
        _member(field, key, (int, float), location, optional=True)
    for key in ("min_exclusive", "max_exclusive"):
        _member(field, key, bool, location, optional=True)
    for key in ("min_elements", "max_elements"):
        count = _member(field, key, int, location, optional=True)
        if count is not None and count < 0:
            raise ValueError(f"{location}.{key}: expected a nonnegative integer")
    allowed = _member(field, "allowed_values", list, location, optional=True)
    if allowed is not None and any(type(v) not in (str, bool, int, float) for v in allowed):
        raise ValueError(f"{location}.allowed_values: expected scalar values")
    _check_type(_member(field, "type", dict, location), f"{location}.type", definitions)
    if "array_element_field" in field:
        _check_field(field["array_element_field"], f"{location}.array_element_field", definitions)


def _check_type(value, location, definitions):
    if type(value) is not dict:
        raise ValueError(f"{location}: expected a type table")
    kind = _member(value, "kind", str, location)
    if kind in SCALAR_KINDS | {"Any", "Self"}:
        return
    if kind == "Scalar":
        kinds = _member(value, "kinds", list, location)
        if not kinds or any(type(k) is not str or k not in SCALAR_KINDS for k in kinds):
            raise ValueError(f"{location}.kinds: expected a nonempty list of scalar kinds")
    elif kind == "Ref":
        name = _member(value, "name", str, location)
        if name not in definitions:
            raise ValueError(f"{location}.name: unknown definition {name!r}")
    elif kind == "Array":
        _member(value, "rectangular", bool, location)
        extent = _member(value, "exact_elements", int, location, optional=True)
        if extent is not None and extent < 0:
            raise ValueError(f"{location}.exact_elements: expected a nonnegative integer")
        _check_type(_member(value, "element_type", dict, location),
                    f"{location}.element_type", definitions)
    elif kind == "Table":
        check_schema(_member(value, "schema", dict, location), f"{location}.schema", definitions)
    elif kind == "TaggedTable":
        _check_tagged(_member(value, "tagged", dict, location), f"{location}.tagged", definitions)
    else:
        raise ValueError(f"{location}.kind: unsupported type {kind!r}")


def _check_tagged(tagged, location, definitions):
    if type(tagged) is not dict:
        raise ValueError(f"{location}: expected a tagged table")
    _member(tagged, "discriminator", str, location)
    alternatives = _member(tagged, "alternatives", dict, location)
    for tag, schema in alternatives.items():
        check_schema(schema, f"{location}.alternatives[{tag!r}]", definitions)


def decode_default(value, location="default_value"):
    """Restore an exported default, preserving nulls at every depth."""
    if type(value) is not dict:
        raise ValueError(f"{location}: expected an encoded default table")
    kind = _member(value, "kind", str, location)
    if kind == "Null":
        return None
    if kind == "Scalar":
        return _member(value, "value", (str, bool, int, float), location)
    if kind == "Array":
        items = _member(value, "items", list, location)
        return [decode_default(item, f"{location}.items[{i}]") for i, item in enumerate(items)]
    if kind == "Table":
        entries = _member(value, "entries", dict, location)
        return {key: decode_default(item, f"{location}.entries[{key!r}]")
                for key, item in entries.items()}
    raise ValueError(f"{location}.kind: unsupported default kind {kind!r}")
