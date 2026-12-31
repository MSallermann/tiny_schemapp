// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Bounded input generation and independent properties shared by randomized tests and
 * libFuzzer.
 */
#include <tiny_schema++/schema.hpp>
#include <span>

namespace fuzz_properties
{
using namespace tiny_schema;

// Throwing keeps property checks active in release builds. Only tiny_schema::Error
// is treated as an expected input rejection; a property failure must escape.
inline void require(bool condition, std::string_view property)
{
    if (!condition)
        throw std::runtime_error("Fuzz property failed: " + std::string{property});
}

/** Reads reproducible choices from a finite byte stream; exhausted input supplies zeroes. */
struct Input
{
    std::span<const std::uint8_t> bytes;
    std::size_t offset = 0;

    std::uint8_t next()
    {
        return offset < bytes.size() ? bytes[offset++] : 0;
    }
    std::size_t choose(std::size_t count)
    {
        return next() % count;
    }

    // Include integer endpoints as well as small numbers likely to exercise bounds.
    std::int64_t integer()
    {
        const auto value = next();
        if (value == 254)
            return std::numeric_limits<std::int64_t>::min();
        if (value == 255)
            return std::numeric_limits<std::int64_t>::max();
        return static_cast<std::int64_t>(value) - 128;
    }

    std::string text()
    {
        std::string result;
        const auto size = choose(16);
        for (std::size_t i = 0; i < size; ++i) result += static_cast<char>(next());
        return result;
    }
};

/** Compares stored values without using serialization or conversion as an oracle. */
inline bool equal(const Value& a, const Value& b)
{
    if (a.holds<Scalar>())
    {
        if (!b.holds<Scalar>())
            return false;
        const auto& left = a.get<Scalar>();
        const auto& right = b.get<Scalar>();
        if (left.index() != right.index())
            return false;
        if (const auto* number = std::get_if<double>(&left))
            return std::bit_cast<std::uint64_t>(*number) ==
                   std::bit_cast<std::uint64_t>(std::get<double>(right));
        return left == right;
    }
    if (a.holds<ArrayValue>())
    {
        if (!b.holds<ArrayValue>())
            return false;
        const auto& left = a.get<ArrayValue>();
        const auto& right = b.get<ArrayValue>();
        if (left.size() != right.size())
            return false;
        for (std::size_t i = 0; i < left.size(); ++i)
            if (!equal(left[i], right[i]))
                return false;
        return true;
    }
    if (!b.holds<TableValue>())
        return false;
    const auto& left = a.get<TableValue>();
    const auto& right = b.get<TableValue>();
    if (left.size() != right.size())
        return false;
    for (const auto& [key, value] : left)
    {
        const auto found = right.find(key);
        if (found == right.end() || !equal(value, found->second))
            return false;
    }
    return true;
}

/** Generates arbitrary values with at most 128 nodes, five container levels, and short keys. */
inline Value arbitrary_value(Input& input, std::size_t& remaining, unsigned depth = 0)
{
    if (remaining == 0)
        return Value{Scalar{std::int64_t{0}}};
    --remaining;
    const auto kind = input.choose(depth < 5 ? 6 : 4);
    if (kind == 0)
        return Value{Scalar{input.integer()}};
    if (kind == 1)
        return Value{Scalar{input.choose(2) != 0}};
    if (kind == 2)
    {
        constexpr double numbers[]{0.0,
                                   -0.0,
                                   0.5,
                                   -1.0,
                                   1e-8,
                                   std::numeric_limits<double>::infinity(),
                                   std::numeric_limits<double>::quiet_NaN()};
        return Value{Scalar{numbers[input.choose(std::size(numbers))]}};
    }
    if (kind == 3)
        return Value{Scalar{input.text()}};
    const auto count = input.choose(4);
    if (kind == 4)
    {
        ArrayValue result;
        for (std::size_t i = 0; i < count && remaining; ++i)
            result.push_back(arbitrary_value(input, remaining, depth + 1));
        return Value{std::move(result)};
    }
    TableValue result;
    for (std::size_t i = 0; i < count && remaining; ++i)
    {
        auto key = std::to_string(i) + input.text();
        result.emplace(std::move(key), arbitrary_value(input, remaining, depth + 1));
    }
    return Value{std::move(result)};
}

template <typename Operation>
bool accepts(Operation operation);

/** Generates a finite recursive table accepted by both self and named references. */
inline TableValue recursive_table(Input& input, unsigned depth, std::size_t& remaining,
                                  bool with_next = true)
{
    --remaining;
    TableValue result;
    result.emplace("value", to_value(input.integer()));
    if (depth == 0)
        return result;

    if (input.choose(2) == 0)
    {
        ArrayValue children;
        for (std::size_t i = 0, count = input.choose(3); i < count && remaining; ++i)
            children.emplace_back(recursive_table(input, depth - 1, remaining, with_next));
        result.emplace("children", Value{std::move(children)});
    }
    if (with_next && remaining && input.choose(3) == 0)
        result.emplace("next", Value{recursive_table(input, depth - 1, remaining, with_next)});
    return result;
}

/** Independent breadth-first traversal of the generated tree, without schema helpers. */
inline std::vector<TableValue*> recursive_tables(TableValue& root)
{
    std::vector<TableValue*> tables{&root};
    for (std::size_t index = 0; index < tables.size(); ++index)
    {
        auto& table = *tables[index];
        if (const auto children = table.find("children"); children != table.end())
            for (auto& child : children->second.get<ArrayValue>())
                tables.push_back(&child.get<TableValue>());
        if (const auto next = table.find("next"); next != table.end())
            tables.push_back(&next->second.get<TableValue>());
    }
    return tables;
}

inline TableValue recursive_model(TableValue root)
{
    for (auto* table : recursive_tables(root)) table->try_emplace("children", ArrayValue{});
    return root;
}

struct RecursiveRecord
{
    std::int64_t value = 0;
    std::vector<RecursiveRecord> children;
};

struct RecursiveBase
{
    virtual ~RecursiveBase() = default;
    virtual std::string_view kind() const = 0;
};
struct RecursivePayload : RecursiveBase
{
    std::int64_t value = 0;
    std::vector<RecursivePayload> children;
    std::string_view kind() const override
    {
        return "node";
    }
};

/** Exercises finite trees, invalid descendants, changing reference graphs, and bindings. */
inline void generated_recursion(Input& input)
{
    const auto depth = static_cast<unsigned>(input.choose(7));
    std::size_t remaining = 128;
    const auto raw = recursive_table(input, depth, remaining);
    const auto before = raw;
    const auto expected = recursive_model(raw);
    const Schema self_schema{Field::Int("value"),
                             Field::Array("children", Schema::self).default_empty(),
                             Field::Table("next", Schema::self).optional()};
    const auto count = 1 + input.choose(5);
    const auto name = [](std::size_t i) { return "node" + std::to_string(i); };
    std::unordered_map<std::string, Schema> definitions;
    for (std::size_t i = 0; i < count; ++i)
        definitions.emplace(
            name(i),
            Schema{Field::Int("value"),
                   Field::Array("children", Schema::ref(name(input.choose(count)))).default_empty(),
                   Field::Table("next", Schema::ref(name(input.choose(count)))).optional()});
    const auto named_schema =
        Schema::Definitions(name(input.choose(count)), std::move(definitions));

    auto invalid = raw;
    const auto tables = recursive_tables(invalid);
    auto& changed = *tables[input.choose(tables.size())];
    switch (input.choose(6))
    {
        case 0:
            changed.erase("value");
            break;
        case 1:
            changed.at("value") = to_value("wrong");
            break;
        case 2:
            changed.insert_or_assign("children", to_value(false));
            break;
        case 3:
            changed.insert_or_assign("children", Value{ArrayValue{to_value(1)}});
            break;
        case 4:
            changed.insert_or_assign("next", to_value(1));
            break;
        case 5:
            changed.emplace("unexpected.key", to_value(1));
            break;
    }
    const auto meta = exported_schema_schema();

    const auto check = [&](const Schema& schema)
    {
        const Config config(raw, schema, "recursive");
        require(equal(Value{config.values()}, Value{expected}),
                "recursive normalization changed values or missed a descendant default");
        require(equal(Value{raw}, Value{before}), "recursive validation changed its input");
        require(!accepts([&] { Config rejected(invalid, schema); }),
                "an invalid recursive descendant was accepted");
        const Config again(config.values(), schema, "recursive");
        require(equal(Value{config.values()}, Value{again.values()}),
                "recursive normalization is not idempotent");
        const auto exported = export_schema(schema);
        const Config exported_config(exported, meta, "exported");
        require(
            exported_config.get<std::int64_t>("format_version") == exported_schema_format_version,
            "recursive export has the wrong format version");
        require(exported_config.contains("definitions") == !schema.definitions.empty(),
                "recursive export lost definitions");
    };
    check(self_schema);
    check(named_schema);

    // Rings have a finite interpretation exactly when a stopping point exists.
    const bool stops = input.choose(2) != 0;
    const auto stop = input.choose(count);
    const bool defaults = input.choose(2) != 0;
    std::unordered_map<std::string, Schema> ring;
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto target = Schema::ref(name((i + 1) % count));
        auto field = defaults ? Field::Array("next", target) : Field::Table("next", target);
        if (defaults)
            field.default_value(
                Value{stops && i == stop ? ArrayValue{} : ArrayValue{TableValue{}}});
        else if (stops && i == stop)
            field.optional();
        ring.emplace(name(i), Schema{field});
    }
    const auto cycle = Schema::Definitions(name(input.choose(count)), std::move(ring));
    require(accepts([&] { cycle.validate(); }) == stops,
            "recursive graph termination disagrees with its stopping point");
    auto missing = named_schema;
    missing.fields.push_back(Field::Array("missing", Schema::ref("undefined")).optional());
    require(!accepts([&] { missing.validate(); }), "missing recursive reference was accepted");

    remaining = 128;
    const auto binding_raw = recursive_table(input, depth, remaining, false);
    const auto binding_expected = recursive_model(binding_raw);
    const auto binding = bind<RecursiveRecord>()
                             .field(Field::Int("value"), &RecursiveRecord::value)
                             .field(Field::Array("children", Schema::self).default_empty(),
                                    &RecursiveRecord::children);
    const Value source{binding_raw};
    const auto record = binding.read(ValueView(source));
    require(equal(binding.write(record), Value{binding_expected}),
            "self-recursive binding changed the tree");
    const auto named_binding = bind<RecursiveRecord>(named_schema)
                                   .field("value", &RecursiveRecord::value)
                                   .field("children", &RecursiveRecord::children);
    require(
        equal(named_binding.write(named_binding.read(ValueView(source))), Value{binding_expected}),
        "named recursive binding changed the tree");

    const auto payload = bind<RecursivePayload>()
                             .field(Field::Int("value"), &RecursivePayload::value)
                             .field(Field::Array("children", Schema::self).default_empty(),
                                    &RecursivePayload::children);
    const auto tagged_binding =
        tagged<std::unique_ptr<RecursiveBase>>("kind").add_case("node", payload);
    auto tagged_expected = binding_expected;
    for (auto* table : recursive_tables(tagged_expected)) table->emplace("kind", to_value("node"));
    auto tagged_raw = binding_raw;
    tagged_raw.emplace("kind", to_value("node"));
    const Value tagged_source{std::move(tagged_raw)};
    const auto object = tagged_binding.read(ValueView(tagged_source));
    const auto encoded = tagged_binding.write(object);
    require(equal(encoded, Value{tagged_expected}),
            "tagged recursive binding changed the tree or lost a discriminator");
    require(equal(tagged_binding.write(tagged_binding.read(ValueView(encoded))), encoded),
            "tagged recursive binding cannot reload its output");
}

/** Builds known-valid integer tensors independently of Tensor's writer. */
inline Value rectangular_value(Input& input, std::span<const std::size_t> shape)
{
    if (shape.empty())
        return Value{Scalar{input.integer()}};
    ArrayValue result;
    for (std::size_t i = 0; i < shape.front(); ++i)
        result.push_back(rectangular_value(input, shape.subspan(1)));
    return Value{std::move(result)};
}

/** Reference shape and row-major leaves; an empty axis leaves deeper extents unobservable. */
template <std::size_t Rank>
struct TensorModel
{
    std::array<std::size_t, Rank> shape{};
    std::vector<std::int64_t> data;
};

/**
 * Checks whole levels breadth-first, independently of the library's recursive
 * normalization and ArrayShape helper. This detects widths that differ across planes.
 */
template <std::size_t Rank>
std::optional<TensorModel<Rank>> tensor_model(const Value& value, std::span<const Extent> extents)
{
    TensorModel<Rank> model;
    std::vector<const Value*> level{&value};
    for (std::size_t axis = 0; axis < Rank; ++axis)
    {
        if (level.empty())
            break;
        if (!level.front()->holds<ArrayValue>())
            return std::nullopt;
        const auto width = level.front()->get<ArrayValue>().size();
        if (extents[axis].size && width != *extents[axis].size)
            return std::nullopt;
        model.shape[axis] = width;
        std::vector<const Value*> next;
        for (const Value* entry : level)
        {
            if (!entry->holds<ArrayValue>())
                return std::nullopt;
            const auto& array = entry->get<ArrayValue>();
            if (array.size() != width)
                return std::nullopt;
            for (const auto& child : array) next.push_back(&child);
        }
        level = std::move(next);
    }
    for (const Value* entry : level)
    {
        if (!entry->holds<Scalar>())
            return std::nullopt;
        const auto* integer = std::get_if<std::int64_t>(&entry->get<Scalar>());
        if (!integer)
            return std::nullopt;
        model.data.push_back(*integer);
    }
    return model;
}

/** Returns false only for an expected library rejection, never for a failed property. */
template <typename Operation>
bool accepts(Operation operation)
{
    try
    {
        operation();
        return true;
    }
    catch (const Error&)
    {
        return false;
    }
}

/** Checks acceptance, shape, contents, fixed extents, round trips, and input immutability. */
template <std::size_t Rank>
void check_tensor(const Value& value, const std::vector<Extent>& extents)
{
    const Value before = value;
    const std::vector<Extent> dynamic(Rank, Extent::Dynamic);
    const auto model = tensor_model<Rank>(value, dynamic);
    const bool converted = accepts(
        [&]
        {
            const auto tensor = ValueView(value, "grid").as<Tensor<std::int64_t, Rank>>();
            require(model.has_value(), "tensor converter accepted malformed input");
            require(tensor.shape() == model->shape, "tensor shape differs from reference");
            require(tensor.data() == model->data, "tensor row-major data differs from reference");
            require(equal(to_value(tensor), value), "tensor round trip changed its value");
        });
    require(converted == model.has_value(), "tensor converter rejected valid input");

    // Test both unconstrained and mixed fixed/dynamic schemas against the reference,
    // rather than merely comparing two library paths that share implementation code.
    for (const auto& declaration : {dynamic, extents})
    {
        const auto expected = tensor_model<Rank>(value, declaration);
        const Schema schema{Field::Int("grid").tensor(declaration)};
        const bool valid = accepts(
            [&]
            {
                const Config config(make_table({{"grid", value}}), schema);
                require(expected.has_value(), "tensor schema accepted malformed input");
                require(equal(config.at("grid"), value), "tensor validation changed input values");
            });
        require(valid == expected.has_value(), "tensor schema rejected valid input");
    }
    require(equal(before, value), "tensor validation or conversion mutated its input");
}

/** Mixes valid tensors, mutations within valid tensors, and unrelated value trees. */
template <std::size_t Rank>
void generated_tensor(Input& input)
{
    std::array<std::size_t, Rank> shape{};
    for (auto& width : shape) width = input.choose(4);
    std::vector<Extent> extents;
    for (std::size_t axis = 0; axis < Rank; ++axis)
    {
        const auto choice = input.choose(5);
        extents.push_back(choice == 0 ? Extent::Dynamic : Extent{choice - 1});
    }
    const auto mode = input.choose(3);
    std::size_t remaining = 128;
    auto value = mode == 2 ? arbitrary_value(input, remaining) : rectangular_value(input, shape);
    if (mode == 1)
    {
        Value* target = &value;
        while (target->holds<ArrayValue>() && !target->get<ArrayValue>().empty() && input.choose(2))
        {
            auto& array = target->get<ArrayValue>();
            target = &array[input.choose(array.size())];
        }
        *target = arbitrary_value(input, remaining);
    }
    check_tensor<Rank>(value, extents);
}

/** Changes every table's insertion order and bucket layout, retaining its logical contents. */
inline Value reorder(const Value& value)
{
    if (value.holds<Scalar>())
        return value;
    if (value.holds<ArrayValue>())
    {
        ArrayValue result;
        for (const auto& child : value.get<ArrayValue>()) result.push_back(reorder(child));
        return Value{std::move(result)};
    }
    const auto& table = value.get<TableValue>();
    std::vector<std::string> keys;
    for (const auto& [key, child] : table) keys.push_back(key);
    std::sort(keys.rbegin(), keys.rend());
    TableValue result;
    result.rehash(table.size() * 3 + 7);
    for (const auto& key : keys) result.emplace(key, reorder(table.at(key)));
    return Value{std::move(result)};
}

/** Exercises defaults, nested tables, maps, tags, and deterministic normalization/errors. */
inline void generated_config(Input& input)
{
    const Schema entry{Field::Int("count").min(0).default_value(2),
                       Field::String("label").default_value("default")};
    const Schema mode = Schema::Tagged("kind", {{"entry", entry}, {"empty", Schema{}}});
    const Schema schema{
        Field::Table("entries", entry).array().default_empty(),
        Field::Map("weights", Field::Float(no_name).min(0.0).max(1.0))
            .default_value(make_table_value({})),
        Field::Table("mode", mode).default_value(make_table_value({{"kind", "empty"}}))};
    TableValue raw;
    ArrayValue entries;
    for (std::size_t i = 0, count = input.choose(4); i < count; ++i)
    {
        TableValue values;
        if (input.choose(2))
            values.emplace("count", to_value(input.choose(16)));
        if (input.choose(2))
            values.emplace("label", to_value(input.text()));
        entries.emplace_back(std::move(values));
    }
    if (input.choose(2))
        raw.emplace("entries", Value{std::move(entries)});
    TableValue weights;
    for (std::size_t i = 0, count = input.choose(4); i < count; ++i)
    {
        // Read choices in a fixed order so corpus inputs replay identically across compilers.
        auto key = std::to_string(i) + input.text();
        auto value = to_value(input.choose(11) / 10.0);
        weights.emplace(std::move(key), std::move(value));
    }
    if (input.choose(2))
        raw.emplace("weights", Value{std::move(weights)});
    if (input.choose(2))
        raw.emplace("mode", make_table_value({{"kind", "entry"}}));

    const bool known_valid = input.choose(2) == 0;
    if (!known_valid)
    {
        constexpr std::string_view keys[]{"entries", "weights", "mode", "unknown"};
        const std::string key{keys[input.choose(std::size(keys))]};
        std::size_t remaining = 128;
        raw.insert_or_assign(key, arbitrary_value(input, remaining));
    }
    const Value before{raw};
    std::string diagnostic;
    std::optional<Config> config;
    try
    {
        config.emplace(raw, schema);
    }
    catch (const Error& error)
    {
        diagnostic = format_error(error);
    }
    require(!known_valid || config.has_value(), "normalization rejected known-valid input");
    require(equal(Value{raw}, before), "normalization mutated raw input");
    if (config)
    {
        const Config again(config->values(), schema);
        require(equal(Value{again.values()}, Value{config->values()}),
                "normalization is not idempotent");
        require(
            config->contains("entries") && config->contains("weights") && config->contains("mode"),
            "normalization omitted defaults");
        for (const auto item : (*config)["entries"].as_array())
        {
            require(item.as_table().contains("count") && item.as_table().contains("label"),
                    "normalization omitted nested defaults");
        }
    }
    const auto reordered = reorder(before);
    std::string reordered_diagnostic;
    std::optional<Config> reordered_config;
    try
    {
        reordered_config.emplace(reordered.get<TableValue>(), schema);
    }
    catch (const Error& error)
    {
        reordered_diagnostic = format_error(error);
    }
    require(config.has_value() == reordered_config.has_value(), "table order changed acceptance");
    require(diagnostic == reordered_diagnostic, "table order changed diagnostics");
    if (config)
        require(equal(Value{config->values()}, Value{reordered_config->values()}),
                "table order changed normalized values");
}

/** Generates independent known failures and checks completeness plus callback gating. */
inline void generated_report(Input& input)
{
    Schema child;
    TableValue raw;
    std::vector<std::string> failures;
    for (std::size_t i = 0, count = 1 + input.choose(8); i < count; ++i)
    {
        const auto name = "field" + std::to_string(i);
        child.fields.push_back(Field::Int(name).min(1));
        const auto mode = input.choose(3);
        if (mode != 0)
            raw.emplace(name, to_value(mode == 1 ? 0 : 1));
        if (mode != 2)
            failures.push_back("root.child." + name +
                               (mode == 0 ? ": missing required value; expected an integer."
                                          : ": expected a value >= 1, got 0."));
    }
    unsigned calls = 0;
    const unsigned rejected = input.next() & 3;
    for (unsigned i = 0; i < 2; ++i)
        child.add_validator(
            [&, i](const Config&)
            {
                ++calls;
                if (rejected & (1u << i))
                    throw Error("callback " + std::to_string(i));
            });
    const auto field_failures = failures.size();
    if (failures.empty())
        for (unsigned i = 0; i < 2; ++i)
            if (rejected & (1u << i))
                failures.push_back(
                    "Error while validating table 'root.child'\n  caused by: callback " +
                    std::to_string(i));
    unsigned parent_calls = 0;
    Schema parent{Field::Table("child", child)};
    parent.add_validator([&](const Config&) { ++parent_calls; });
    std::string diagnostic;
    const bool valid = accepts(
        [&]
        {
            try
            {
                Config config(make_table({{"child", raw}}), parent, "root");
            }
            catch (const Error& error)
            {
                diagnostic = format_error(error);
                throw;
            }
        });
    require(valid == failures.empty(), "validation accepted/rejected the wrong generated record");
    require(calls == (field_failures == 0 ? 2u : 0u),
            "child validator gating or continuation failed");
    require(parent_calls == (failures.empty() ? 1u : 0u),
            "parent validator ran on invalid children");
    if (failures.size() == 1)
        require(diagnostic == failures.front(), "single failure lost its context");
    else if (!failures.empty())
    {
        const auto prefix =
            "Configuration validation failed (" + std::to_string(failures.size()) + " errors):";
        require(diagnostic.starts_with(prefix), "aggregate omitted or duplicated failures");
        std::size_t position = prefix.size();
        for (const auto& failure : failures)
        {
            // Field errors are single-line; callback causes have dedicated fixed regression tests.
            const auto first_line = failure.substr(0, failure.find('\n'));
            const auto found = diagnostic.find(first_line, position);
            require(found != std::string::npos, "aggregate lost or reordered a failure");
            position = found + first_line.size();
        }
    }
}

/** Runs one bounded property family. The same bytes always reproduce the same case. */
inline void exercise(std::span<const std::uint8_t> bytes)
{
    Input input{bytes};
    switch (input.choose(4))
    {
        case 0:
            switch (input.choose(4))
            {
                case 0:
                    generated_tensor<1>(input);
                    break;
                case 1:
                    generated_tensor<2>(input);
                    break;
                case 2:
                    generated_tensor<3>(input);
                    break;
                case 3:
                    generated_tensor<4>(input);
                    break;
            }
            break;
        case 1:
            generated_config(input);
            break;
        case 2:
            generated_report(input);
            break;
        case 3:
            generated_recursion(input);
            break;
    }
}
}  // namespace fuzz_properties
