# SPDX-License-Identifier: MIT
"""Small exported-schema fixtures shared by the two renderer test suites."""


def encoded_default(value):
    if value is None:
        return {"kind": "Null"}
    if isinstance(value, list):
        return {"kind": "Array", "items": [encoded_default(item) for item in value]}
    if isinstance(value, dict):
        return {"kind": "Table", "entries": {key: encoded_default(item)
                                             for key, item in value.items()}}
    return {"kind": "Scalar", "value": value}


def schema(*fields, **options):
    return {"format_version": 2, "fields": list(fields), "allow_extra_entries": False, **options}


def field(name, kind="String", **options):
    value_type = {"kind": kind} if isinstance(kind, str) else kind
    if "default_value" in options:
        options["default_value"] = encoded_default(options["default_value"])
    return {"name": name, "type": value_type, "unnamed": False, "optional": False, **options}


def array(element, **options):
    return {"kind": "Array", "element_type": element, "rectangular": False, **options}
