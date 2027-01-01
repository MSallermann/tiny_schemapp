# Recursive configurations

Start with the [recursive tree example](../examples/recursive-configurations.md)
for a complete TOML-to-C++ round trip. This chapter explains reference resolution,
termination rules, and mutual recursion between different types.
The [named definitions example](../examples/named-definitions.md) walks through
a file inventory with nested folders, showing named references, selecting a root,
and schema export.

## Recursive schemas

Use `Schema::self` when a child table follows the schema containing its field:

```cpp
const Schema node{
    Field::Int("value"),
    Field::Array("children", Schema::self).default_empty(),
    Field::Table("next", Schema::self).optional()};

const Config tree(make_table({
    {"value", 1},
    {"children", ArrayValue{make_table_value({{"value", 2}})}},
    {"next", make_table_value({{"value", 3}})}}), node);
```

Each child receives the same field checks, defaults, and cross-field validators.
Errors include the complete path, such as `children[0].value`. Empty child arrays
and absent optional tables terminate branches. `Schema::validate()` rejects
unavoidable self recursion before any input is processed. This includes required
self tables and required arrays whose every dimension must be nonempty (through
exact lengths or `.min_elements()`). An empty dimension can terminate a nested
array. A defaulted self table still has no stopping point: an omitted key inserts
another table. Optionality and defaults cannot be combined. These checks also
apply to nested schemas and each tagged alternative. `Config` invokes them
automatically before normalizing input.

```cpp
const Schema impossible{Field::Table("next", Schema::self)};
impossible.validate();  // throws Error: requires infinite recursion through schema references
```

The marker is stored without an owning pointer. Copying or moving a schema keeps
its self references relative to that schema. Array wrappers preserve the scope;
an explicit nested schema establishes a new scope. Within a tagged alternative,
`self` refers to that alternative's payload schema, including its inserted
discriminator field, rather than selecting among the other alternatives.

`Field::Table("children", Schema::self).array()` is equivalent to the array
factory above. For low-level type composition, use `Type::table(Schema::self)`.
An extra-entry type resolves `self` against its owning schema too; the implicit
schema created by `Field::Map` therefore establishes a new scope.

Defaults must also terminate. For example, a self table defaulting to `{}` would
keep inserting another copy of that default. Definition validation checks default
expansion without constructing a configuration or running callbacks. Repeated
expansion of the same field's default along a branch throws `Error`, even if an
explicit input could override the offending default. Finite defaults and reuse
of a default in separate sibling branches are allowed. A runtime guard remains
in place as well. This termination check does not evaluate arbitrary validator
callbacks or replace the usual type and constraint checks on default contents.

`export_schema(node)` represents each reference as a type with `kind = "Self"`,
so recursive definitions remain finite when exported. `exported_schema_schema()`
accepts this marker. Both self and named references use the `RefType` descriptor:
an absent `name` means self. Custom `Type::visit` visitors must handle `RefType`
in addition to the existing scalar, array, table, and tagged types.

For mutually recursive schemas, declare a named collection and choose its root:

```cpp
const auto expression = Schema::Definitions("expression", {
    {"expression", Schema::Tagged("kind", {
        {"number", Schema{Field::Int("value")}},
        {"negate", Schema{Field::Table("operand", Schema::ref("expression"))}}
    })}
});
```

`Schema::ref(name)` works with `Field::Table`, `Field::Array`, `Field::Map`, and
`Type::table`. References can point forward or back to any member of the
collection. Ordinary nested schemas inherit the collection; a nested
`Schema::Definitions` establishes an independent namespace. The collection owns
its schemas, while references store only names, so copies and moves are safe and
recursion creates no ownership cycles. The root is copied from the selected
definition; subsequent edits to the root's fields affect that outer table only.
Use `collection.definition("name")` to select another root while retaining the
collection needed to resolve its references. This returns a schema copy and
throws for an unknown name. A selected definition owning its own collection
keeps that inner namespace.

Schema copies duplicate their immediate fields and callbacks, but share nested
types, element fields, tagged alternatives, and named definitions through pointers.
Editing a shared pointee changes every schema using it. Finish building nested
definitions before sharing them, or use `auto editable = schema.deep_copy()`
before editing nested declarations independently. This copies all named
definitions while keeping self and named references symbolic, so recursive
resolution and nested namespaces still work. See
[copying and editing schemas](schemas.md#copying-and-editing-schemas) for sharing
within the copy and callback capture semantics. `Value` and `Config` copies
already own independent trees.

Self and named references share resolution, default expansion, and definition
validation. The termination check follows the whole graph: a table needs finite
values for all required fields; a tagged schema needs a finite alternative.
Optional fields and arrays that can be empty provide stopping points. Every
declared definition must be usable, even if an input would never select it.
Unknown names, mandatory cycles, and nonterminating defaults fail `validate()`
and fail `Config` before input validation.

### Reading recursive values

After constructing `Config`, use the ordinary accessors at every depth. With
`tree` from the first example above:

```cpp
const auto children = tree.get<std::vector<Config>>("children");
const int child_value = children.front().get<int>("value");  // 2
const auto grandchildren = children.front().get<std::vector<Config>>("children");
// grandchildren is empty: the child's default has already been inserted.

if (tree.contains("next")) {
    const Config next = tree.get<Config>("next");
    const int next_value = next.get<int>("value");  // 3
}
```

These child configurations own copies of their subtrees. Reading them does not
rerun validation. Optional fields remain absent; check
`contains()` before reading them. The same accessors work for named references:
references describe validation, while the stored values are ordinary tables and
arrays. A `Config` retains the normalized values, not the schema or its definitions.

Use borrowed views to traverse a tree without copying each subtree:

```cpp
int sum_node(TableView node)
{
    int total = node["value"].as<int>();
    for (auto child : node["children"].as_array())
        total += sum_node(child.as_table());
    if (node.contains("next"))
        total += sum_node(node["next"].as_table());
    return total;
}

int total = tree.get<int>("value");
for (auto child : tree["children"].as_array())
    total += sum_node(child.as_table());
if (tree.contains("next"))
    total += sum_node(tree["next"].as_table());
// total == 6
```

Keep `tree` alive while using its views. To construct recursive C++ objects,
use [recursive record bindings](#recursive-record-bindings).

## Recursive record bindings

For self recursion, declare the recursive field and map its member normally:

```cpp
struct TreeNode
{
    int value = 0;
    std::vector<TreeNode> children;
};

const auto mapping = bind<TreeNode>()
    .field(Field::Int("value").min(0), &TreeNode::value)
    .field(Field::Array("children", Schema::self).default_empty(), &TreeNode::children);

const Value raw = make_table_value({
    {"value", 1},
    {"children", ArrayValue{make_table_value({{"value", 2}})}}});
const TreeNode root = mapping.read(ValueView(raw));
// root.children.front().value == 2; its children vector is empty.

const Config saved = mapping.to_config(root);
const TreeNode restored = mapping.from_config(saved);
const auto children = saved.get<std::vector<TreeNode>>("children", mapping);
```

When a member has no default converter, the binding supplies its own record
conversion. This composes through supported vectors, fixed arrays, and maps,
including nested containers. Getter/setter fields support the same fallback.
An available default converter or a `convert_with()` policy takes precedence.
No global registration occurs, so standalone `get<TreeNode>()` still needs the
binding as its converter. Copies and moves use the receiving binding, without
retaining a pointer to the original object.

`Schema::self` still controls validation, independently of C++ conversion. For
example, `Field::Map("children", Schema::self)` makes self refer to the map's
implicit schema. Use a named node reference when a map's values should follow
the enclosing node's schema.

Both reading and writing validate the recursive schema. With automatic member
assignment, self recursion through vectors and fixed arrays validates each node
once per operation. Reading
constructs those children from borrowed views of already-normalized values;
writing gathers their values before validating the complete tree. This also works
inside tagged payloads: self children retain their case's discriminator in saved
values. The selected payload's root discriminator is removed before construction.

The optimization applies only when the reference resolves to the current binding's
schema. Different child schemas, named definition copies, explicit converters, and
default converters enforce their own contracts independently and can revisit
descendants. An `.initialize()` callback receives an owning `Config` for each node;
recursive initialization copies normalized subtrees without rerunning validators.
A custom `construct()` callback also receives an owning `Config`; copying subtrees
and any explicit conversions in that callback have their usual cost.
`read(ValueView(raw))` avoids a separate input `Config` validation. Use borrowed
views when only traversing normalized values.

`.optional()` permits an absent key; ordinary member mappings then keep the
member's initial value. The built-in `std::optional<T>` converter handles an
optional value when a converter for `T` is available, including an explicit child
binding. Empty optionals write `Null`, which TOML omits from tables; see
[optional values](values.md#optional-values).

A recursive link still needs a suitable C++ representation: a `Node` cannot
contain a `std::optional<Node>` member directly, because the optional stores its
value inline. Pointer-based links need a custom converter defining construction
and empty-link behavior. There are no general default smart-pointer converters;
the [tagged pointer adapter](tagged.md#tagged-bindings-and-storage) is a separate
storage policy for tagged bindings.

### Named definitions and mutual recursion

Start with [Name and reuse schemas](../examples/named-definitions.md) for a
complete file inventory example. It uses named definitions with one recursive
type; the example below extends this to two types that refer to each other.

Supply the existing schema to `bind<T>(schema)` and map its fields by name.
The binding keeps that schema's definitions and uses the same reference resolver
and termination checks as `Config`. It checks the complete schema immediately,
so unresolved names and mandatory recursion fail before any values are read.
Duplicate field mappings and unknown field names also fail immediately.
Mapping order may differ from declaration order. Unmapped fields still validate;
when saving, unmapped required fields need defaults because only mapped getters
supply values. Passing a new `Field` adds a new declaration; it cannot overwrite
an existing field.

Different C++ record types need their respective converters. `defer_converter<T>`
accepts a function returning a converter or binding, and calls it only when a
value is read or written. This avoids reentering binding initialization and
removes the need for a handwritten forwarding converter:

```cpp
struct Leaf;
struct Branch
{
    std::string label;
    std::vector<Leaf> leaves;
};
struct Leaf
{
    int weight = 0;
    std::vector<Branch> branches;
};

const Schema& forest_schema()
{
    static const auto schema = Schema::Definitions("branch", {
        {"branch", Schema{Field::String("label"),
                          Field::Array("leaves", Schema::ref("leaf")).default_empty()}},
        {"leaf", Schema{Field::Int("weight").min(0),
                        Field::Array("branches", Schema::ref("branch")).default_empty()}}
    });
    return schema;
}

const RecordBinding<Branch>& branch_binding();
const RecordBinding<Leaf>& leaf_binding();

const RecordBinding<Branch>& branch_binding()
{
    static const auto binding = bind<Branch>(forest_schema())
        .field("label", &Branch::label)
        .field("leaves", member(&Branch::leaves).convert_with(defer_converter<Leaf>(leaf_binding)));
    return binding;
}

const RecordBinding<Leaf>& leaf_binding()
{
    static const auto binding = bind<Leaf>(forest_schema().definition("leaf"))
        .field("weight", &Leaf::weight)
        .field("branches", member(&Leaf::branches).convert_with(defer_converter<Branch>(branch_binding)));
    return binding;
}
```

Each binding initializes without calling the other one. Use the same `read`,
`from_config`, and `to_config` operations as for the self-recursive example:

```cpp
const Branch root{"root", {Leaf{2, {Branch{"child", {}}}}}};
const Config saved = branch_binding().to_config(root);
const Branch restored = branch_binding().from_config(saved);
// restored.leaves.front().branches.front().label == "child"
```

The deferred factory is owned by value. Captured references must outlive the
converter, and the factory must return a completed converter when called.
It follows the ordinary converter contract, including container composition and
validation by the selected binding; it adds no reference registry or schema types.
`bind<T>(schema)` accepts field-based table roots. Tagged roots still use a tagged
binding or a custom converter.
