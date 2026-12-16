# Architecture and implementation status

The native C++17 codec is split into a schema/value layer, recursive
validation, protocol-specific Binary and Compact readers/writers, and an MZX
ABI v1 adapter. The adapter converts Mozhi maps/arrays/scalars to native
values, invokes the same validation and codec code as the standalone tests,
and converts results back without retaining runtime-owned input pointers.

Core defaults cap a payload at 64 MiB, a container at one million elements,
and recursion at 64 levels. The MZX adapter applies a smaller payload limit
because it returns Base64 through an ABI string. The implementation uses
standard C++17 and has no external dependencies.

IDL parsing, schema construction helpers, generated Apache fixtures, JSON
Protocol, message framing, Parquet metadata, benchmarks, and a live `mz pkg`
container/import check remain future work. The exact MZX v1 value and module
descriptor layout is used; the runtime itself was not available locally to
build or load an MZX container.
