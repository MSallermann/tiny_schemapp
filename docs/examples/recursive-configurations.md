# 17. Load a recursive tree

A run plan can contain nested groups of stages. Each stage has a name, a step
count, and child stages of the same type. The depth is determined by the input,
so declaring a fixed number of nested bindings would not work.

`Schema::self` makes the child array use the enclosing stage schema. Mapping
`std::vector<Stage>` then reuses the same record binding for each child.
No global converter or manually captured pointer to the binding is needed.

## input.toml

```toml
name = "run"

[[children]]
name = "warmup"
steps = 100

[[children]]
name = "production"

[[children.children]]
name = "sample"
steps = 1000

[[children.children]]
name = "relax"
steps = 200
```

Each `[[children.children]]` belongs to the most recently declared
`[[children]]`, which is `production` here.

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

struct Stage
{
    std::string name;
    std::int64_t steps = 0;
    std::vector<Stage> children;
};

std::int64_t total_steps(const Stage& stage)
{
    auto total = stage.steps;
    for (const auto& child : stage.children)
        total += total_steps(child);
    return total;
}

int main()
{
    using namespace tiny_schema;

    auto binding = bind<Stage>()
        .field(Field::String("name"), &Stage::name)
        .field(Field::Int("steps").min(0).default_value(0), &Stage::steps)
        .field(Field::Array("children", Schema::self).default_empty(), &Stage::children);

    try
    {
        auto plan = tiny_schema::toml::load("input.toml", binding);
        std::cout << plan.name << ": " << total_steps(plan) << " total steps" << std::endl;
        tiny_schema::toml::write_file(plan, "effective.toml", binding);

        auto restored = tiny_schema::toml::load("effective.toml", binding);
        std::cout << "Reloaded: " << total_steps(restored) << " total steps" << std::endl;
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << std::endl;
        return 1;
    }
}
```

## Result

The program prints `run: 1300 total steps` and `Reloaded: 1300 total steps`.
Defaults apply at every depth: groups get zero steps, and leaves get empty child
arrays. The saved `effective.toml` contains these values; formatting may differ:

```toml
name = "run"
steps = 0

[[children]]
name = "warmup"
steps = 100
children = []

[[children]]
name = "production"
steps = 0

[[children.children]]
name = "sample"
steps = 1000
children = []

[[children.children]]
name = "relax"
steps = 200
children = []
```

Try a negative step count in `sample`: the error identifies
`children[1].children[0].steps`. An input containing only `name = "run"` also
works, producing a leaf with zero steps.

The empty child array is a stopping point. Requiring a child table of
`Schema::self` at every node would describe an infinite tree; schema validation
rejects such a definition before reading data.

Self recursion here works because the children are the same C++ type as their
parent. The [named definitions example](named-definitions.md) shows how
`Schema::Definitions` and `Schema::ref` let fields refer to schemas by name,
using a file inventory with nested folders.

When different C++ types refer back to one another, also connect their bindings
with `defer_converter<T>()`. See
[mutual recursion](../advanced/recursion.md#named-definitions-and-mutual-recursion)
for that extension.

[Previous: Choose storage for tagged configurations](type-erasure.md) ·
[Next: Export and render a schema](schema-export.md)
