# mozhi-thrift

Native C++ Apache Thrift struct codecs for Mozhi, exposed through the
documented MZX ABI v1. The current implementation supports schema-driven
Binary Protocol and Compact Protocol encoding/decoding of structs, strict
value checks, bounded input, and unknown-field skipping.

## Build and test

```bash
make test-native
make module-so
```

`make module-so` builds `build/native/mozhi-thrift.so`. The package was verified
with Mozhi 3.18.0 and produced a Linux x86_64 MZX container, which was loaded
and exercised with the live `mozhi_thrift` example.

## Mozhi API

The package exports the native module as `thrift`. Supply a schema descriptor
with explicit field IDs. Binary data is represented as Base64 strings across
the MZX ABI (which has no binary value type); map values are represented as
arrays of `[key, value]` pairs so non-string Thrift keys remain representable.

```mozhi
import mozhi_thrift

let schema = {
    name: "User",
    fields: [
        {id: 1, name: "name", type: "string", required: true},
        {id: 2, name: "age", type: "i32"}
    ]
}
let user = {name: "Crossberry", age: 25}
let encoded = mozhi_thrift.encode(user, schema, "compact")
let decoded = mozhi_thrift.decode(encoded, schema, "compact")
echo(decoded.name)
echo(decoded.age)
```

Supported type descriptors:

- Primitive strings: `bool`, `byte`, `i16`, `i32`, `i64`, `double`, `string`,
  `binary`, and `enum` (an integer-valued enum).
- Lists and sets: `{type: "list"|"set", element: <type>}`.
- Maps: `{type: "map", key: <type>, value: <type>}`. At the Mozhi boundary,
  provide each map as `[[key, value], ...]`.
- Nested structs: `{type: "struct", name: "...", fields: [...]}`.

`encode(value, schema, protocol?)` returns Base64. `decode(base64, schema,
protocol?)` returns a Mozhi map; omitted protocol means `binary`. `validate`
returns `true` or a structured Thrift error value. `protocol(name)` validates
and returns `binary` or `compact`; `version()` returns the package version.

## Scope and compatibility

The native codec implements Thrift **struct payloads**, not RPC message
framing. IDL parsing/code generation, JSON Protocol, service/union semantics,
default values, Parquet metadata, and Apache-generated interoperability
fixtures are not implemented yet. The checked-in wire fixtures are small
protocol-reference vectors; successful round trips alone are not presented as
Apache interoperability proof. See [`docs/protocols.md`](docs/protocols.md)
and [`docs/api.md`](docs/api.md) for precise limitations.

The code has no Python or other language-runtime dependency. Native modules run
inside the Mozhi process with its privileges; only load trusted MZX artifacts.
