# Reproducible runs

## Archiving reproducible runs

Save the effective settings used by the numerical code, after applying any
application-level overrides or resolving automatic choices. Archive the actual
random seed, not just a request to choose one automatically.

For files that must remain useful across software releases:

- Give the application's configuration format a version. The
  [simulation example](../../examples/simulation_settings.hpp) requires
  `config_version = 1` and rejects missing or unsupported versions. Changing
  field meanings or units may require a new version even if their types stay the same.
- Record the code revision/build information of the program actually running,
  alongside its settings and results. A revision copied from an old input file
  is not necessarily the current executable's revision.
- Archive external input files, or identifiers that let you retrieve their exact
  contents. Saving a filename does not save that file. Document units and how
  relative paths are resolved in the application.

These are application conventions, not special tiny_schema fields. Version
migrations should be explicit application code that transforms raw values before
validating them against the current schema. Tiny_schema does not automatically
migrate old files, save simulation state, or guarantee identical results across
different numerical libraries, hardware, or parallel execution.
