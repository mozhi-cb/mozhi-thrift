# Protocol support

The current native implementation reads and writes a single Thrift struct
payload. It does not include message headers, RPC framing, or transport
framing.

## Binary Protocol

Implemented: field type and signed 16-bit field ID headers, big-endian scalar
integers and doubles, length-prefixed UTF-8 strings and binary values, list/set
and map headers, nested structs, STOP markers, required-field checks, and
unknown-field skipping.

## Compact Protocol

Implemented: signed integer ZigZag/varint encoding, little-endian doubles,
delta field IDs with explicit-ID fallback, inline boolean field values,
compact collection/map headers, nested structs, STOP markers, and
unknown-field skipping.

## Not yet implemented

JSON Protocol, RPC message framing, IDL parsing and compilation, protocol
negotiation, union-specific one-field semantics, defaults, and Parquet
metadata structures are not supported. The checked-in byte vectors test
selected encodings from the Apache protocol descriptions; they are not
Apache-generated fixtures and do not establish interoperability on their own.
