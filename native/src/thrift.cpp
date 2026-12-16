#include "thrift.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace mozhi::thrift {
namespace {

[[noreturn]] void fail(const char* code, const std::string& message) {
    throw Error(code, message);
}

bool valid_utf8(const std::string& value) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(value.data());
    std::size_t i = 0;
    while (i < value.size()) {
        const auto first = bytes[i++];
        if (first <= 0x7f) continue;
        std::uint32_t codepoint;
        unsigned continuation;
        if (first >= 0xc2 && first <= 0xdf) {
            codepoint = first & 0x1f;
            continuation = 1;
        } else if (first >= 0xe0 && first <= 0xef) {
            codepoint = first & 0x0f;
            continuation = 2;
        } else if (first >= 0xf0 && first <= 0xf4) {
            codepoint = first & 0x07;
            continuation = 3;
        } else {
            return false;
        }
        if (continuation > value.size() - i) return false;
        for (unsigned j = 0; j < continuation; ++j) {
            const auto next = bytes[i++];
            if ((next & 0xc0) != 0x80) return false;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if ((continuation == 1 && codepoint < 0x80) ||
            (continuation == 2 && codepoint < 0x800) ||
            (continuation == 3 && codepoint < 0x10000) ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff) ||
            codepoint > 0x10ffff) {
            return false;
        }
    }
    return true;
}

void check_depth(std::size_t depth, const Limits& limits) {
    if (depth > limits.max_depth) {
        fail("THR010", "maximum nesting depth exceeded");
    }
}

void validate_schema_impl(const Type& schema, const Limits& limits,
                          std::size_t depth) {
    check_depth(depth, limits);
    switch (schema.kind) {
    case Kind::list:
    case Kind::set:
        if (!schema.value) fail("THR002", "container element type is missing");
        validate_schema_impl(*schema.value, limits, depth + 1);
        return;
    case Kind::map:
        if (!schema.key || !schema.value)
            fail("THR002", "map key or value type is missing");
        validate_schema_impl(*schema.key, limits, depth + 1);
        validate_schema_impl(*schema.value, limits, depth + 1);
        return;
    case Kind::structure: {
        if (schema.fields.size() > limits.max_container_items)
            fail("THR010", "schema field count exceeds configured limit");
        std::map<std::int16_t, bool> ids;
        std::map<std::string, bool> names;
        for (const auto& field : schema.fields) {
            if (field.id == 0 || !ids.emplace(field.id, true).second)
                fail("THR003", "field identifiers must be unique and nonzero");
            if (field.name.empty() || !names.emplace(field.name, true).second)
                fail("THR009", "field names must be nonempty and unique");
            if (!field.type) fail("THR002", "field type is missing: " + field.name);
            validate_schema_impl(*field.type, limits, depth + 1);
        }
        return;
    }
    default:
        return;
    }
}

void validate_value(const Value& value, const Type& schema,
                    const Limits& limits, std::size_t depth) {
    check_depth(depth, limits);
    if (value.kind != schema.kind) {
        fail("THR009", "value kind does not match schema type");
    }

    switch (schema.kind) {
    case Kind::boolean:
    case Kind::real:
    case Kind::string:
        if (value.bytes.size() > limits.max_bytes) {
            fail("THR010", "string exceeds configured byte limit");
        }
        if (!valid_utf8(value.bytes)) fail("THR009", "string is not valid UTF-8");
        return;
    case Kind::binary:
        if (value.bytes.size() > limits.max_bytes) {
            fail("THR010", "binary value exceeds configured byte limit");
        }
        return;
    case Kind::byte:
        if (value.integer < -128 || value.integer > 127) {
            fail("THR009", "byte value is outside the signed 8-bit range");
        }
        return;
    case Kind::i16:
        if (value.integer < -32768 || value.integer > 32767) {
            fail("THR009", "i16 value is outside the signed 16-bit range");
        }
        return;
    case Kind::i32:
    case Kind::enumeration:
        if (value.integer < std::numeric_limits<std::int32_t>::min() ||
            value.integer > std::numeric_limits<std::int32_t>::max()) {
            fail("THR009", "i32 value is outside the signed 32-bit range");
        }
        return;
    case Kind::i64:
        return;
    case Kind::list:
    case Kind::set:
        if (!schema.value) fail("THR002", "container element type is missing");
        if (value.items.size() > limits.max_container_items) {
            fail("THR010", "container item limit exceeded");
        }
        for (const auto& item : value.items) {
            validate_value(item, *schema.value, limits, depth + 1);
        }
        return;
    case Kind::map:
        if (!schema.key || !schema.value) {
            fail("THR002", "map key or value type is missing");
        }
        if (value.entries.size() > limits.max_container_items) {
            fail("THR010", "container item limit exceeded");
        }
        for (const auto& entry : value.entries) {
            validate_value(entry.first, *schema.key, limits, depth + 1);
            validate_value(entry.second, *schema.value, limits, depth + 1);
        }
        return;
    case Kind::structure: {
        std::map<std::int16_t, const Field*> by_id;
        std::map<std::string, std::int16_t> by_name;
        for (const auto& field : schema.fields) {
            if (field.id == 0 || !by_id.emplace(field.id, &field).second) {
                fail("THR003", "field identifiers must be unique and nonzero");
            }
            if (!field.type || !by_name.emplace(field.name, field.id).second) {
                fail("THR002", "field type is missing or field name is duplicated");
            }
        }
        for (const auto& item : value.fields) {
            const auto field = by_id.find(item.first);
            if (field == by_id.end()) {
                fail("THR009", "value contains an unknown field identifier");
            }
            validate_value(item.second, *field->second->type, limits, depth + 1);
        }
        for (const auto& field : schema.fields) {
            if (field.required && value.fields.find(field.id) == value.fields.end()) {
                fail("THR004", "missing required field: " + field.name);
            }
        }
        return;
    }
    }
    fail("THR002", "unsupported schema type");
}

enum class BinaryType : std::uint8_t {
    stop = 0, boolean = 2, byte = 3, real = 4, i16 = 6, i32 = 8,
    i64 = 10, string = 11, structure = 12, map = 13, set = 14, list = 15
};

enum class CompactType : std::uint8_t {
    stop = 0, boolean = 1, byte = 3, i16 = 4, i32 = 5, i64 = 6,
    real = 7, binary = 8, list = 9, set = 10, map = 11, structure = 12
};

BinaryType binary_type(Kind kind) {
    switch (kind) {
    case Kind::boolean: return BinaryType::boolean;
    case Kind::byte: return BinaryType::byte;
    case Kind::i16: return BinaryType::i16;
    case Kind::i32:
    case Kind::enumeration: return BinaryType::i32;
    case Kind::i64: return BinaryType::i64;
    case Kind::real: return BinaryType::real;
    case Kind::string:
    case Kind::binary: return BinaryType::string;
    case Kind::list: return BinaryType::list;
    case Kind::set: return BinaryType::set;
    case Kind::map: return BinaryType::map;
    case Kind::structure: return BinaryType::structure;
    }
    fail("THR002", "unsupported schema type");
}

CompactType compact_type(Kind kind) {
    switch (kind) {
    case Kind::boolean: return CompactType::boolean;
    case Kind::byte: return CompactType::byte;
    case Kind::i16: return CompactType::i16;
    case Kind::i32:
    case Kind::enumeration: return CompactType::i32;
    case Kind::i64: return CompactType::i64;
    case Kind::real: return CompactType::real;
    case Kind::string:
    case Kind::binary: return CompactType::binary;
    case Kind::list: return CompactType::list;
    case Kind::set: return CompactType::set;
    case Kind::map: return CompactType::map;
    case Kind::structure: return CompactType::structure;
    }
    fail("THR002", "unsupported schema type");
}

class Writer {
public:
    Writer(Protocol protocol, const Limits& limits)
        : protocol_(protocol), limits_(limits) {}

    void structure(const Value& value, const Type& schema, std::size_t depth) {
        check_depth(depth, limits_);
        std::int16_t last_field = 0;
        for (const auto& field : schema.fields) {
            const auto found = value.fields.find(field.id);
            if (found == value.fields.end()) continue;
            if (protocol_ == Protocol::binary) {
                byte(static_cast<std::uint8_t>(binary_type(field.type->kind)));
                i16(field.id);
                write_value(found->second, *field.type, depth + 1, false);
            } else {
                const auto type = compact_type(field.type->kind);
                if (field.type->kind == Kind::boolean) {
                    compact_field_header(field.id, last_field,
                        found->second.boolean ? 1 : 2);
                } else {
                    compact_field_header(field.id, last_field,
                        static_cast<std::uint8_t>(type));
                    write_value(found->second, *field.type, depth + 1, false);
                }
            }
            last_field = field.id;
        }
        byte(0);
    }

    std::vector<std::uint8_t> finish() { return std::move(data_); }

private:
    void ensure(std::size_t extra) {
        if (extra > limits_.max_bytes || data_.size() > limits_.max_bytes - extra) {
            fail("THR010", "encoded payload exceeds configured byte limit");
        }
    }

    void byte(std::uint8_t value) {
        ensure(1);
        data_.push_back(value);
    }

    void i16(std::int16_t value) {
        const auto v = static_cast<std::uint16_t>(value);
        byte(static_cast<std::uint8_t>(v >> 8));
        byte(static_cast<std::uint8_t>(v));
    }

    void i32(std::int32_t value) {
        const auto v = static_cast<std::uint32_t>(value);
        for (int shift = 24; shift >= 0; shift -= 8) {
            byte(static_cast<std::uint8_t>(v >> shift));
        }
    }

    void i64(std::int64_t value) {
        const auto v = static_cast<std::uint64_t>(value);
        for (int shift = 56; shift >= 0; shift -= 8) {
            byte(static_cast<std::uint8_t>(v >> shift));
        }
    }

    void varuint(std::uint64_t value) {
        while ((value & ~std::uint64_t{0x7f}) != 0) {
            byte(static_cast<std::uint8_t>((value & 0x7f) | 0x80));
            value >>= 7;
        }
        byte(static_cast<std::uint8_t>(value));
    }

    static std::uint64_t zigzag(std::int64_t value) {
        return (static_cast<std::uint64_t>(value) << 1) ^
               static_cast<std::uint64_t>(value >> 63);
    }

    void compact_field_header(std::int16_t id, std::int16_t last,
                              std::uint8_t type) {
        const auto delta = static_cast<int>(id) - static_cast<int>(last);
        if (delta > 0 && delta <= 15) {
            byte(static_cast<std::uint8_t>((delta << 4) | type));
        } else {
            byte(type);
            varuint(zigzag(id));
        }
    }

    void string_bytes(const std::string& value, bool compact) {
        if (value.size() > limits_.max_bytes ||
            value.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
            fail("THR010", "string exceeds configured byte limit");
        }
        if (compact) varuint(value.size());
        else i32(static_cast<std::int32_t>(value.size()));
        ensure(value.size());
        data_.insert(data_.end(), value.begin(), value.end());
    }

    void write_value(const Value& value, const Type& schema,
                     std::size_t depth, bool collection_bool) {
        check_depth(depth, limits_);
        switch (schema.kind) {
        case Kind::boolean:
            if (protocol_ == Protocol::compact) {
                byte(value.boolean ? 1 : 2);
            } else {
                byte(value.boolean ? 1 : 0);
            }
            (void)collection_bool;
            break;
        case Kind::byte:
            byte(static_cast<std::uint8_t>(static_cast<std::int8_t>(value.integer)));
            break;
        case Kind::i16:
            if (protocol_ == Protocol::compact) varuint(zigzag(value.integer));
            else i16(static_cast<std::int16_t>(value.integer));
            break;
        case Kind::i32:
        case Kind::enumeration:
            if (protocol_ == Protocol::compact) varuint(zigzag(value.integer));
            else i32(static_cast<std::int32_t>(value.integer));
            break;
        case Kind::i64:
            if (protocol_ == Protocol::compact) varuint(zigzag(value.integer));
            else i64(value.integer);
            break;
        case Kind::real: {
            std::uint64_t bits;
            std::memcpy(&bits, &value.real, sizeof(bits));
            if (protocol_ == Protocol::compact) {
                for (unsigned shift = 0; shift < 64; shift += 8)
                    byte(static_cast<std::uint8_t>(bits >> shift));
            } else {
                for (int shift = 56; shift >= 0; shift -= 8)
                    byte(static_cast<std::uint8_t>(bits >> shift));
            }
            break;
        }
        case Kind::string:
        case Kind::binary:
            string_bytes(value.bytes, protocol_ == Protocol::compact);
            break;
        case Kind::structure:
            structure(value, schema, depth + 1);
            break;
        case Kind::list:
        case Kind::set: {
            const auto count = value.items.size();
            if (count > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
                fail("THR010", "container exceeds the protocol's signed 32-bit size limit");
            }
            if (protocol_ == Protocol::binary) {
                byte(static_cast<std::uint8_t>(binary_type(schema.value->kind)));
                i32(static_cast<std::int32_t>(count));
            } else {
                const auto item_type = static_cast<std::uint8_t>(compact_type(schema.value->kind));
                if (count <= 14) byte(static_cast<std::uint8_t>((count << 4) | item_type));
                else {
                    byte(static_cast<std::uint8_t>(0xf0 | item_type));
                    varuint(count);
                }
            }
            for (const auto& item : value.items) {
                write_value(item, *schema.value, depth + 1, true);
            }
            break;
        }
        case Kind::map: {
            const auto count = value.entries.size();
            if (count > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
                fail("THR010", "container exceeds the protocol's signed 32-bit size limit");
            }
            if (protocol_ == Protocol::binary) {
                byte(static_cast<std::uint8_t>(binary_type(schema.key->kind)));
                byte(static_cast<std::uint8_t>(binary_type(schema.value->kind)));
                i32(static_cast<std::int32_t>(count));
            } else {
                varuint(count);
                if (count != 0) {
                    byte(static_cast<std::uint8_t>(
                        (static_cast<std::uint8_t>(compact_type(schema.key->kind)) << 4) |
                        static_cast<std::uint8_t>(compact_type(schema.value->kind))));
                }
            }
            for (const auto& entry : value.entries) {
                write_value(entry.first, *schema.key, depth + 1, true);
                write_value(entry.second, *schema.value, depth + 1, true);
            }
            break;
        }
        }
    }

    Protocol protocol_;
    const Limits& limits_;
    std::vector<std::uint8_t> data_;
};

class Reader {
public:
    Reader(const std::uint8_t* data, std::size_t size, Protocol protocol,
           const Limits& limits)
        : data_(data), size_(size), protocol_(protocol), limits_(limits) {
        if (size > limits.max_bytes) fail("THR010", "input exceeds configured byte limit");
        if (size != 0 && data == nullptr) fail("THR008", "null input buffer");
    }

    Value structure(const Type& schema, std::size_t depth) {
        check_depth(depth, limits_);
        Value result = Value::structure_value({});
        std::map<std::int16_t, const Field*> by_id;
        for (const auto& field : schema.fields) {
            if (!field.type || field.id == 0 ||
                !by_id.emplace(field.id, &field).second) {
                fail("THR003", "schema has a missing type or invalid field identifier");
            }
        }
        std::int16_t last_field = 0;
        for (;;) {
            std::int16_t field_id;
            std::uint8_t wire_type;
            bool bool_value = false;
            if (protocol_ == Protocol::binary) {
                wire_type = byte();
                if (wire_type == 0) break;
                field_id = i16();
            } else {
                const auto header = byte();
                wire_type = header & 0x0f;
                if (wire_type == 0) break;
                const auto delta = header >> 4;
                if (delta == 0) {
                    const auto decoded_id = unzigzag(varuint());
                    if (decoded_id < std::numeric_limits<std::int16_t>::min() ||
                        decoded_id > std::numeric_limits<std::int16_t>::max()) {
                        fail("THR008", "compact field identifier is out of range");
                    }
                    field_id = static_cast<std::int16_t>(decoded_id);
                } else {
                    const auto decoded_id = static_cast<int>(last_field) + delta;
                    if (decoded_id > std::numeric_limits<std::int16_t>::max()) {
                        fail("THR008", "compact field identifier is out of range");
                    }
                    field_id = static_cast<std::int16_t>(decoded_id);
                }
                if (wire_type == 1 || wire_type == 2) {
                    bool_value = wire_type == 1;
                }
            }
            if (field_id == 0) fail("THR003", "field identifier zero is reserved");
            last_field = field_id;
            const auto found = by_id.find(field_id);
            if (found == by_id.end()) {
                skip(wire_type, depth + 1, protocol_ == Protocol::compact);
                continue;
            }
            const auto& field = *found->second;
            const auto expected = protocol_ == Protocol::binary
                ? static_cast<std::uint8_t>(binary_type(field.type->kind))
                : static_cast<std::uint8_t>(compact_type(field.type->kind));
            if ((protocol_ == Protocol::binary && wire_type != expected) ||
                (protocol_ == Protocol::compact &&
                 (field.type->kind == Kind::boolean
                      ? (wire_type != 1 && wire_type != 2)
                      : wire_type != expected))) {
                fail("THR008", "wire type does not match field schema");
            }
            Value decoded = field.type->kind == Kind::boolean &&
                            protocol_ == Protocol::compact
                ? Value::boolean_value(bool_value)
                : read_value(*field.type, depth + 1, false);
            if (!result.fields.emplace(field_id, std::move(decoded)).second) {
                fail("THR008", "duplicate field identifier in struct");
            }
        }
        for (const auto& field : schema.fields) {
            if (field.required && result.fields.find(field.id) == result.fields.end()) {
                fail("THR004", "missing required field: " + field.name);
            }
        }
        return result;
    }

    void require_finished() {
        if (position_ != size_) fail("THR008", "trailing bytes after Thrift struct");
    }

private:
    std::uint8_t byte() {
        if (position_ >= size_) fail("THR008", "truncated Thrift payload");
        return data_[position_++];
    }

    std::uint64_t unsigned_be(unsigned count) {
        std::uint64_t result = 0;
        for (unsigned i = 0; i < count; ++i) result = (result << 8) | byte();
        return result;
    }

    std::int16_t i16() { return static_cast<std::int16_t>(unsigned_be(2)); }
    std::int32_t i32() { return static_cast<std::int32_t>(unsigned_be(4)); }
    std::int64_t i64() { return static_cast<std::int64_t>(unsigned_be(8)); }

    std::uint64_t varuint() {
        std::uint64_t result = 0;
        for (unsigned shift = 0; shift < 64; shift += 7) {
            const auto current = byte();
            if (shift == 63 && (current & 0xfe) != 0) {
                fail("THR008", "varint overflows 64 bits");
            }
            result |= static_cast<std::uint64_t>(current & 0x7f) << shift;
            if ((current & 0x80) == 0) return result;
        }
        fail("THR008", "unterminated varint");
    }

    static std::int64_t unzigzag(std::uint64_t value) {
        return static_cast<std::int64_t>((value >> 1) ^
               (std::uint64_t{0} - (value & 1)));
    }

    std::size_t count(bool compact) {
        std::uint64_t n;
        if (compact) n = varuint();
        else {
            const auto raw = i32();
            if (raw < 0) fail("THR008", "negative container size");
            n = static_cast<std::uint32_t>(raw);
        }
        if (n > limits_.max_container_items ||
            n > std::numeric_limits<std::size_t>::max()) {
            fail("THR010", "container item limit exceeded");
        }
        return static_cast<std::size_t>(n);
    }

    std::string string_bytes(bool compact) {
        std::uint64_t raw_length;
        if (compact) raw_length = varuint();
        else {
            const auto signed_length = i32();
            if (signed_length < 0) fail("THR008", "negative string or binary length");
            raw_length = static_cast<std::uint32_t>(signed_length);
        }
        if (raw_length > limits_.max_bytes ||
            raw_length > std::numeric_limits<std::size_t>::max()) {
            fail("THR010", "string or binary length exceeds configured byte limit at byte " +
                               std::to_string(position_));
        }
        const auto length = static_cast<std::size_t>(raw_length);
        if (length > size_ - position_) fail("THR008", "truncated string or binary value");
        if (length == 0) return {};
        std::string result(reinterpret_cast<const char*>(data_ + position_), length);
        position_ += length;
        return result;
    }

    Value read_value(const Type& schema, std::size_t depth, bool collection_bool) {
        check_depth(depth, limits_);
        switch (schema.kind) {
        case Kind::boolean: {
            const auto v = byte();
            if (protocol_ == Protocol::compact) {
                if (v != 1 && v != 2) fail("THR008", "invalid compact boolean");
                return Value::boolean_value(v == 1);
            }
            if (v != 0 && v != 1) fail("THR008", "invalid binary boolean");
            return Value::boolean_value(v != 0);
        }
        case Kind::byte:
            return Value::integer_value(Kind::byte,
                static_cast<std::int8_t>(byte()));
        case Kind::i16:
            return Value::integer_value(Kind::i16, protocol_ == Protocol::compact
                ? unzigzag(varuint()) : i16());
        case Kind::i32:
        case Kind::enumeration:
            return Value::integer_value(schema.kind, protocol_ == Protocol::compact
                ? unzigzag(varuint()) : i32());
        case Kind::i64:
            return Value::integer_value(Kind::i64, protocol_ == Protocol::compact
                ? unzigzag(varuint()) : i64());
        case Kind::real: {
            std::uint64_t bits = 0;
            if (protocol_ == Protocol::compact) {
                for (unsigned shift = 0; shift < 64; shift += 8)
                    bits |= static_cast<std::uint64_t>(byte()) << shift;
            } else {
                bits = unsigned_be(8);
            }
            double number;
            std::memcpy(&number, &bits, sizeof(number));
            return Value::real_value(number);
        }
        case Kind::string:
            return Value::string_value(string_bytes(protocol_ == Protocol::compact));
        case Kind::binary:
            return Value::binary_value(string_bytes(protocol_ == Protocol::compact));
        case Kind::structure:
            return structure(schema, depth + 1);
        case Kind::list:
        case Kind::set: {
            std::size_t n;
            if (protocol_ == Protocol::binary) {
                const auto type = byte();
                if (type != static_cast<std::uint8_t>(binary_type(schema.value->kind)))
                    fail("THR008", "container element type does not match schema");
                n = count(false);
            } else {
                const auto header = byte();
                const auto type = header & 0x0f;
                if (type != static_cast<std::uint8_t>(compact_type(schema.value->kind)))
                    fail("THR008", "container element type does not match schema");
                n = (header >> 4) == 15 ? count(true) : header >> 4;
                if (n > limits_.max_container_items)
                    fail("THR010", "container item limit exceeded");
            }
            std::vector<Value> items;
            items.reserve(n);
            for (std::size_t i = 0; i < n; ++i)
                items.push_back(read_value(*schema.value, depth + 1, true));
            return Value::sequence_value(schema.kind, std::move(items));
        }
        case Kind::map: {
            std::size_t n;
            if (protocol_ == Protocol::binary) {
                const auto key_type = byte();
                const auto value_type = byte();
                if (key_type != static_cast<std::uint8_t>(binary_type(schema.key->kind)) ||
                    value_type != static_cast<std::uint8_t>(binary_type(schema.value->kind)))
                    fail("THR008", "map type does not match schema");
                n = count(false);
            } else {
                n = count(true);
                if (n == 0) return Value::map_value({});
                const auto header = byte();
                if ((header >> 4) != static_cast<std::uint8_t>(compact_type(schema.key->kind)) ||
                    (header & 0x0f) != static_cast<std::uint8_t>(compact_type(schema.value->kind)))
                    fail("THR008", "map type does not match schema");
            }
            std::vector<std::pair<Value, Value>> entries;
            entries.reserve(n);
            for (std::size_t i = 0; i < n; ++i) {
                auto key = read_value(*schema.key, depth + 1, true);
                auto value = read_value(*schema.value, depth + 1, true);
                entries.emplace_back(std::move(key), std::move(value));
            }
            return Value::map_value(std::move(entries));
        }
        }
        (void)collection_bool;
        fail("THR002", "unsupported schema type");
    }

    void skip(std::uint8_t type, std::size_t depth, bool compact,
              bool compact_field = true) {
        check_depth(depth, limits_);
        if (compact) {
            switch (static_cast<CompactType>(type)) {
            case CompactType::stop: return;
            case CompactType::boolean:
                if (!compact_field) (void)byte();
                return;
            case CompactType::byte: (void)byte(); return;
            case CompactType::i16:
            case CompactType::i32:
            case CompactType::i64: (void)varuint(); return;
            case CompactType::real: for (int i = 0; i < 8; ++i) (void)byte(); return;
            case CompactType::binary: (void)string_bytes(true); return;
            case CompactType::list:
            case CompactType::set: {
                const auto header = byte();
                const auto n = (header >> 4) == 15 ? count(true) : header >> 4;
                if (n > limits_.max_container_items) fail("THR010", "container item limit exceeded");
                for (std::size_t i = 0; i < n; ++i)
                    skip(header & 0x0f, depth + 1, true, false);
                return;
            }
            case CompactType::map: {
                const auto n = count(true);
                if (n == 0) return;
                const auto types = byte();
                for (std::size_t i = 0; i < n; ++i) {
                    skip(types >> 4, depth + 1, true, false);
                    skip(types & 0x0f, depth + 1, true, false);
                }
                return;
            }
            case CompactType::structure: {
                std::int16_t last = 0;
                for (;;) {
                    const auto header = byte();
                    const auto child = header & 0x0f;
                    if (child == 0) return;
                    const auto delta = header >> 4;
                    if (delta == 0) {
                        const auto decoded_id = unzigzag(varuint());
                        if (decoded_id < std::numeric_limits<std::int16_t>::min() ||
                            decoded_id > std::numeric_limits<std::int16_t>::max()) {
                            fail("THR008", "compact field identifier is out of range");
                        }
                        last = static_cast<std::int16_t>(decoded_id);
                    } else {
                        const auto decoded_id = static_cast<int>(last) + delta;
                        if (decoded_id > std::numeric_limits<std::int16_t>::max())
                            fail("THR008", "compact field identifier is out of range");
                        last = static_cast<std::int16_t>(decoded_id);
                    }
                    if (last == 0) fail("THR003", "field identifier zero is reserved");
                    skip(child, depth + 1, true, true);
                }
            }
            }
        } else {
            switch (static_cast<BinaryType>(type)) {
            case BinaryType::stop: return;
            case BinaryType::boolean:
            case BinaryType::byte: (void)byte(); return;
            case BinaryType::i16: (void)i16(); return;
            case BinaryType::i32: (void)i32(); return;
            case BinaryType::i64:
            case BinaryType::real: (void)i64(); return;
            case BinaryType::string: (void)string_bytes(false); return;
            case BinaryType::list:
            case BinaryType::set: {
                const auto child = byte();
                const auto n = count(false);
                for (std::size_t i = 0; i < n; ++i) skip(child, depth + 1, false);
                return;
            }
            case BinaryType::map: {
                const auto key = byte();
                const auto value = byte();
                const auto n = count(false);
                for (std::size_t i = 0; i < n; ++i) {
                    skip(key, depth + 1, false);
                    skip(value, depth + 1, false);
                }
                return;
            }
            case BinaryType::structure:
                for (;;) {
                    const auto child = byte();
                    if (child == 0) return;
                    if (i16() == 0) fail("THR003", "field identifier zero is reserved");
                    skip(child, depth + 1, false);
                }
            }
        }
        fail("THR008", "unknown wire type while skipping field");
    }

    const std::uint8_t* data_;
    std::size_t size_;
    std::size_t position_ = 0;
    Protocol protocol_;
    const Limits& limits_;
};

} // namespace

Value Value::boolean_value(bool value) {
    Value out{}; out.kind = Kind::boolean; out.boolean = value; return out;
}
Value Value::integer_value(Kind kind, std::int64_t value) {
    Value out{}; out.kind = kind; out.integer = value; return out;
}
Value Value::real_value(double value) {
    Value out{}; out.kind = Kind::real; out.real = value; return out;
}
Value Value::string_value(std::string value) {
    Value out{}; out.kind = Kind::string; out.bytes = std::move(value); return out;
}
Value Value::binary_value(std::string value) {
    Value out{}; out.kind = Kind::binary; out.bytes = std::move(value); return out;
}
Value Value::sequence_value(Kind kind, std::vector<Value> values) {
    Value out{}; out.kind = kind; out.items = std::move(values); return out;
}
Value Value::map_value(std::vector<std::pair<Value, Value>> values) {
    Value out{}; out.kind = Kind::map; out.entries = std::move(values); return out;
}
Value Value::structure_value(std::map<std::int16_t, Value> values) {
    Value out{}; out.kind = Kind::structure; out.fields = std::move(values); return out;
}

Error::Error(std::string code, std::string message)
    : std::runtime_error(std::move(message)), code_(std::move(code)) {}
const std::string& Error::code() const noexcept { return code_; }

void validate(const Value& value, const Type& schema, const Limits& limits) {
    validate_schema_impl(schema, limits, 0);
    validate_value(value, schema, limits, 0);
}

void validate_schema(const Type& schema, const Limits& limits) {
    validate_schema_impl(schema, limits, 0);
}

std::vector<std::uint8_t> encode(const Value& value, const Type& schema,
                                 Protocol protocol, const Limits& limits) {
    validate(value, schema, limits);
    Writer writer(protocol, limits);
    if (schema.kind != Kind::structure) {
        fail("THR002", "top-level Thrift value must be a struct");
    }
    writer.structure(value, schema, 0);
    return writer.finish();
}

Value decode(const std::uint8_t* data, std::size_t size, const Type& schema,
             Protocol protocol, const Limits& limits) {
    validate_schema_impl(schema, limits, 0);
    if (schema.kind != Kind::structure) {
        fail("THR002", "top-level Thrift value must be a struct");
    }
    Reader reader(data, size, protocol, limits);
    auto value = reader.structure(schema, 0);
    reader.require_finished();
    validate(value, schema, limits);
    return value;
}

} // namespace mozhi::thrift
