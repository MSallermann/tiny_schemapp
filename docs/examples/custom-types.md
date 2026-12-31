# 9. Give a scalar an application type

The simulation should carry a `Temperature` object rather than an unlabelled
`double`. Keep the TOML representation as a number in kelvin and adapt it with
a local converter. The application type itself has no tiny_schema methods.

`make_converter<Temperature>()` takes a reader for one input value and a writer
for one object. The same converter works for a single temperature and each
element of an annealing schedule.

## input.toml

```toml
temperature = 310.0
annealing = [350.0, 325.0, 310.0]
```

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <iostream>
#include <stdexcept>
#include <vector>

class Temperature
{
  public:
    explicit Temperature(double kelvin) : kelvin_(kelvin)
    {
        if (!(kelvin > 0.0))
            throw std::invalid_argument("Temperature must be positive");
    }

    double kelvin() const { return kelvin_; }

  private:
    double kelvin_;
};

struct Settings
{
    Temperature temperature{300.0};
    std::vector<Temperature> annealing;
};

int main()
{
    using namespace tiny_schema;

    auto temperature = make_converter<Temperature>(
        [](ValueView input) {
            return Temperature{input.as<double>()};
        },
        [](const Temperature& value) {
            return to_value(value.kelvin());
        });

    auto binding = bind<Settings>()
        .field(Field::Float("temperature").greater_than(0.0),
               member(&Settings::temperature).convert_with(temperature))
        .field(Field::Float("annealing").greater_than(0.0).array(),
               member(&Settings::annealing).convert_with(temperature));

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << settings.temperature.kelvin() << " K, "
                  << settings.annealing.size() << " annealing stages" << std::endl;
        tiny_schema::toml::write_file(settings, "effective.toml", binding);
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << std::endl;
        return 1;
    }
}
```

## Result

The program prints `310 K, 3 annealing stages`. Both C++ members contain
`Temperature` objects, while the saved `effective.toml` uses ordinary numbers:

```toml
temperature = 310.0
annealing = [350.0, 325.0, 310.0]
```

Try a negative entry in `annealing`: the schema rejects it before conversion and
identifies the array entry. The constructor also protects the type when
application code constructs it directly.

This converter is local: creating it does not change the default conversion for
`Temperature`. A different binding could use another representation for the same
type. [Example 11](default-converters.md) makes a conversion the application's
default with `converter<T>`.

For other converter entry points and lifetime rules, see
[custom converters](../advanced/converters.md#external-and-local-converters).

[Previous: Load matrices with tensor fields](tensor-fields.md) ·
[Next: Adapt an application container](custom-containers.md)
