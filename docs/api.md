# Native Mozhi API

The MZX module is imported as `thrift` and exposes `version()`,
`protocol(name)`, `validate(value, schema)`, `encode(value, schema, protocol?)`,
and `decode(base64, schema, protocol?)`. The default protocol is `binary`.
Only `binary` and `compact` are accepted.

## Schema descriptors

A root schema is a map containing `name` and `fields`. Each field requires a
nonzero signed 16-bit `id`, a unique `name`, and a `type`; `required` is an
optional boolean. For example:

```mozhi
let schema = {
    name: "User",
    fields: [
        {id: 1, name: "name", type: "string", required: true},
        {id: 2, name: "age", type: "i32"}
    ]
}
```

Types can be named primitives (`bool`, `byte`, `i16`, `i32`, `i64`, `double`,
`string`, `binary`, `enum`) or descriptors:

```text
{type: "list", element: "i32"}
{type: "set", element: "string"}
{type: "map", key: "string", value: "i64"}
{type: "struct", name: "Address", fields: [...]}
```

Struct values are Mozhi maps keyed by field name. Lists and sets are arrays.
Thrift maps are arrays of two-element `[key, value]` arrays; this preserves
integer and other non-string keys despite the MZX map's string-key restriction.
Binary fields and the protocol payload crossing the MZX boundary are Base64
strings. This avoids representing a byte buffer as millions of individual
Mozhi integer objects.

The MZX ABI v1 has no binary value type, so Base64 is an explicit boundary
representation, not the Thrift wire representation. The native codec itself
uses byte buffers.

Validation rejects type mismatches, out-of-range integers, unknown struct
fields, duplicate/zero schema IDs, missing required fields, invalid UTF-8
strings, and values exceeding resource limits. Errors are returned as Mozhi
error values prefixed with a `THRxxx` code.
