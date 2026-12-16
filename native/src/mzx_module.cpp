#include "mzx_abi.h"
#include "thrift.hpp"

#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>

using mozhi::thrift::Error;
using mozhi::thrift::Field;
using mozhi::thrift::Kind;
using mozhi::thrift::Limits;
using mozhi::thrift::Protocol;
using mozhi::thrift::Type;
using mozhi::thrift::Value;

namespace {

constexpr std::size_t kMaxDepth = 64;
constexpr std::size_t kMaxPayloadBytes = 48 * 1024 * 1024;
constexpr std::size_t kMaxEncodedBytes = 64 * 1024 * 1024;
constexpr std::size_t kMaxContainerItems = 100'000;

std::string string_of(const mz_value* value, const char* context);

std::string base64_encode(const std::string& input) {
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (input.size() > kMaxPayloadBytes)
        throw Error("THR010", "encoded payload exceeds the MZX string limit");
    std::string output;
    output.reserve(((input.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < input.size(); i += 3) {
        const auto first = static_cast<unsigned char>(input[i]);
        const auto second = i + 1 < input.size()
            ? static_cast<unsigned char>(input[i + 1]) : 0;
        const auto third = i + 2 < input.size()
            ? static_cast<unsigned char>(input[i + 2]) : 0;
        output.push_back(alphabet[first >> 2]);
        output.push_back(alphabet[((first & 0x03) << 4) | (second >> 4)]);
        output.push_back(i + 1 < input.size()
            ? alphabet[((second & 0x0f) << 2) | (third >> 6)] : '=');
        output.push_back(i + 2 < input.size() ? alphabet[third & 0x3f] : '=');
    }
    return output;
}

int base64_digit(char character) {
    if (character >= 'A' && character <= 'Z') return character - 'A';
    if (character >= 'a' && character <= 'z') return character - 'a' + 26;
    if (character >= '0' && character <= '9') return character - '0' + 52;
    if (character == '+') return 62;
    if (character == '/') return 63;
    return -1;
}

std::string base64_decode(const mz_value* value) {
    const auto input = string_of(value, "encoded bytes");
    if (input.size() > kMaxEncodedBytes || input.size() % 4 != 0)
        throw Error("THR005", "invalid base64-encoded payload length");
    const auto padding = input.empty() ? 0u
        : input.back() == '=' ? (input.size() > 1 && input[input.size() - 2] == '=' ? 2u : 1u)
                              : 0u;
    if (input.size() / 4 * 3 < padding)
        throw Error("THR005", "invalid base64 padding");
    const auto output_size = input.size() / 4 * 3 - padding;
    if (output_size > kMaxPayloadBytes)
        throw Error("THR010", "decoded payload exceeds the MZX byte limit");
    std::string output;
    output.reserve(output_size);
    for (std::size_t i = 0; i < input.size(); i += 4) {
        const bool last = i + 4 == input.size();
        const int a = base64_digit(input[i]);
        const int b = base64_digit(input[i + 1]);
        const int c = input[i + 2] == '=' ? -2 : base64_digit(input[i + 2]);
        const int d = input[i + 3] == '=' ? -2 : base64_digit(input[i + 3]);
        if (a < 0 || b < 0 || (c < 0 && c != -2) || (d < 0 && d != -2) ||
            (!last && (c < 0 || d < 0)) ||
            (c == -2 && d != -2) || (c == -2 && (b & 0x0f) != 0) ||
            (d == -2 && c >= 0 && (c & 0x03) != 0)) {
            throw Error("THR005", "invalid base64-encoded payload");
        }
        const auto bits = (static_cast<std::uint32_t>(a) << 18) |
                          (static_cast<std::uint32_t>(b) << 12) |
                          (static_cast<std::uint32_t>(c < 0 ? 0 : c) << 6) |
                          static_cast<std::uint32_t>(d < 0 ? 0 : d);
        output.push_back(static_cast<char>((bits >> 16) & 0xff));
        if (c >= 0) output.push_back(static_cast<char>((bits >> 8) & 0xff));
        if (d >= 0) output.push_back(static_cast<char>(bits & 0xff));
    }
    return output;
}

mz_value* allocate_value(mz_type type) {
    auto* value = static_cast<mz_value*>(std::calloc(1, sizeof(mz_value)));
    if (value) value->type = type;
    return value;
}

mz_value* make_int(long long number) {
    auto* value = allocate_value(MZ_VALUE_INT);
    if (value) value->as.i = number;
    return value;
}

mz_value* make_bool(bool boolean) {
    auto* value = allocate_value(MZ_VALUE_BOOL);
    if (value) value->as.b = boolean ? 1 : 0;
    return value;
}

mz_value* make_string(const char* data, std::size_t size) {
    if (size == std::numeric_limits<std::size_t>::max()) return nullptr;
    auto* copy = static_cast<char*>(std::malloc(size + 1));
    if (!copy) return nullptr;
    if (size != 0) std::memcpy(copy, data, size);
    copy[size] = '\0';
    auto* value = allocate_value(MZ_VALUE_STRING);
    if (!value) {
        std::free(copy);
        return nullptr;
    }
    value->as.s.ptr = copy;
    value->as.s.len = size;
    return value;
}

mz_value* make_error(const std::string& message) {
    auto* value = allocate_value(MZ_VALUE_ERROR);
    if (!value) return nullptr;
    auto* copy = static_cast<char*>(std::malloc(message.size() + 1));
    if (!copy) {
        std::free(value);
        return nullptr;
    }
    std::memcpy(copy, message.c_str(), message.size() + 1);
    value->as.e.message = copy;
    return value;
}

void free_value(mz_value* value) {
    if (!value) return;
    switch (value->type) {
    case MZ_VALUE_STRING:
        std::free(const_cast<char*>(value->as.s.ptr));
        break;
    case MZ_VALUE_ERROR:
        std::free(const_cast<char*>(value->as.e.message));
        break;
    case MZ_VALUE_ARRAY:
        for (std::size_t i = 0; i < value->as.a.count; ++i)
            free_value(value->as.a.items[i]);
        std::free(value->as.a.items);
        break;
    case MZ_VALUE_MAP:
        for (std::size_t i = 0; i < value->as.m.count; ++i) {
            std::free(const_cast<char*>(value->as.m.keys[i]));
            free_value(value->as.m.values[i]);
        }
        std::free(const_cast<char**>(value->as.m.keys));
        std::free(value->as.m.values);
        break;
    default:
        break;
    }
    std::free(value);
}

mz_value* make_array() {
    return allocate_value(MZ_VALUE_ARRAY);
}

mz_value* make_map() {
    return allocate_value(MZ_VALUE_MAP);
}

bool array_push(mz_value* array, mz_value* item) {
    if (!array || array->type != MZ_VALUE_ARRAY || !item ||
        array->as.a.count == std::numeric_limits<std::size_t>::max() /
                                 sizeof(mz_value*)) return false;
    const auto count = array->as.a.count + 1;
    auto** grown = static_cast<mz_value**>(
        std::realloc(array->as.a.items, count * sizeof(mz_value*)));
    if (!grown) return false;
    array->as.a.items = grown;
    array->as.a.items[array->as.a.count++] = item;
    return true;
}

bool map_set(mz_value* map, const std::string& key, mz_value* item) {
    if (!map || map->type != MZ_VALUE_MAP || !item ||
        map->as.m.count == std::numeric_limits<std::size_t>::max() /
                               sizeof(mz_value*)) return false;
    for (std::size_t i = 0; i < map->as.m.count; ++i) {
        if (key == map->as.m.keys[i]) return false;
    }
    auto* key_copy = static_cast<char*>(std::malloc(key.size() + 1));
    if (!key_copy) return false;
    std::memcpy(key_copy, key.c_str(), key.size() + 1);

    const auto count = map->as.m.count + 1;
    auto** keys = static_cast<const char**>(
        std::realloc(const_cast<char**>(map->as.m.keys), count * sizeof(char*)));
    if (!keys) {
        std::free(key_copy);
        return false;
    }
    map->as.m.keys = keys;
    auto** values = static_cast<mz_value**>(
        std::realloc(map->as.m.values, count * sizeof(mz_value*)));
    if (!values) {
        map->as.m.keys = keys;
        std::free(key_copy);
        return false;
    }
    map->as.m.values = values;
    map->as.m.keys[map->as.m.count] = key_copy;
    map->as.m.values[map->as.m.count] = item;
    map->as.m.count = count;
    return true;
}

const mz_value* argument(const mz_value* args, std::size_t argc,
                         std::size_t index) {
    if (!args || args->type != MZ_VALUE_ARRAY || index >= argc ||
        index >= args->as.a.count) return nullptr;
    return args->as.a.items[index];
}

const mz_value* map_get(const mz_value* map, const char* key) {
    if (!map || map->type != MZ_VALUE_MAP || !key) return nullptr;
    for (std::size_t i = 0; i < map->as.m.count; ++i) {
        if (map->as.m.keys[i] && std::strcmp(map->as.m.keys[i], key) == 0)
            return map->as.m.values[i];
    }
    return nullptr;
}

std::string string_of(const mz_value* value, const char* context) {
    if (!value || value->type != MZ_VALUE_STRING || !value->as.s.ptr) {
        throw Error("THR009", std::string(context) + " must be a string");
    }
    if (value->as.s.len > 64 * 1024 * 1024) {
        throw Error("THR010", std::string(context) + " exceeds the string limit");
    }
    return std::string(value->as.s.ptr, value->as.s.len);
}

Kind kind_of(const std::string& name) {
    if (name == "bool" || name == "boolean") return Kind::boolean;
    if (name == "byte" || name == "i8") return Kind::byte;
    if (name == "i16") return Kind::i16;
    if (name == "i32") return Kind::i32;
    if (name == "i64") return Kind::i64;
    if (name == "double") return Kind::real;
    if (name == "string") return Kind::string;
    if (name == "binary") return Kind::binary;
    if (name == "list") return Kind::list;
    if (name == "set") return Kind::set;
    if (name == "map") return Kind::map;
    if (name == "struct") return Kind::structure;
    if (name == "enum") return Kind::enumeration;
    throw Error("THR002", "unknown Thrift type: " + name);
}

Type type_from_spec(const mz_value* spec, std::size_t depth);

std::vector<Field> fields_from_spec(const mz_value* fields, std::size_t depth) {
    if (!fields || fields->type != MZ_VALUE_ARRAY) {
        throw Error("THR009", "schema fields must be an array");
    }
    if (fields->as.a.count > 32767) {
        throw Error("THR010", "schema field count exceeds the limit");
    }
    std::vector<Field> result;
    result.reserve(fields->as.a.count);
    for (std::size_t i = 0; i < fields->as.a.count; ++i) {
        const auto* field = fields->as.a.items[i];
        const auto* id = map_get(field, "id");
        const auto* name = map_get(field, "name");
        const auto* type = map_get(field, "type");
        if (!id || id->type != MZ_VALUE_INT ||
            id->as.i < std::numeric_limits<std::int16_t>::min() ||
            id->as.i > std::numeric_limits<std::int16_t>::max()) {
            throw Error("THR003", "field id must be a signed 16-bit integer");
        }
        if (id->as.i == 0) throw Error("THR003", "field id zero is reserved");
        const auto field_name = string_of(name, "field name");
        if (field_name.empty() || field_name.find('\0') != std::string::npos)
            throw Error("THR009", "field name must be nonempty and contain no NUL");
        auto field_type = std::make_shared<Type>(type_from_spec(type, depth + 1));
        const auto* required = map_get(field, "required");
        if (required && required->type != MZ_VALUE_BOOL)
            throw Error("THR009", "field required flag must be boolean");
        result.push_back({static_cast<std::int16_t>(id->as.i), field_name,
                          std::move(field_type),
                          required && required->as.b != 0});
    }
    return result;
}

Type type_from_spec(const mz_value* spec, std::size_t depth) {
    if (depth > kMaxDepth) throw Error("THR010", "schema nesting limit exceeded");
    if (spec && spec->type == MZ_VALUE_STRING) {
        Type type{};
        type.kind = kind_of(string_of(spec, "type"));
        if (type.kind == Kind::list || type.kind == Kind::set ||
            type.kind == Kind::map || type.kind == Kind::structure) {
            throw Error("THR002", "container and struct types require a descriptor");
        }
        return type;
    }
    if (!spec || spec->type != MZ_VALUE_MAP) {
        throw Error("THR002", "type must be a type name or descriptor map");
    }
    Type type{};
    type.kind = kind_of(string_of(map_get(spec, "type"), "type"));
    switch (type.kind) {
    case Kind::list:
    case Kind::set:
        type.value = std::make_shared<Type>(
            type_from_spec(map_get(spec, "element"), depth + 1));
        break;
    case Kind::map:
        type.key = std::make_shared<Type>(
            type_from_spec(map_get(spec, "key"), depth + 1));
        type.value = std::make_shared<Type>(
            type_from_spec(map_get(spec, "value"), depth + 1));
        break;
    case Kind::structure:
        type.name = string_of(map_get(spec, "name"), "struct name");
        type.fields = fields_from_spec(map_get(spec, "fields"), depth + 1);
        break;
    default:
        break;
    }
    return type;
}

Type schema_from_mz(const mz_value* schema) {
    if (!schema || schema->type != MZ_VALUE_MAP)
        throw Error("THR009", "schema must be a map");
    Type type{};
    type.kind = Kind::structure;
    const auto* name = map_get(schema, "name");
    if (name) type.name = string_of(name, "schema name");
    type.fields = fields_from_spec(map_get(schema, "fields"), 0);
    return type;
}

Value value_from_mz(const mz_value* source, const Type& schema,
                    std::size_t depth) {
    if (depth > kMaxDepth) throw Error("THR010", "value nesting limit exceeded");
    if (!source) throw Error("THR009", "value contains a missing element");
    switch (schema.kind) {
    case Kind::boolean:
        if (source->type != MZ_VALUE_BOOL) throw Error("THR009", "expected boolean value");
        return Value::boolean_value(source->as.b != 0);
    case Kind::byte:
    case Kind::i16:
    case Kind::i32:
    case Kind::i64:
    case Kind::enumeration:
        if (source->type != MZ_VALUE_INT) throw Error("THR009", "expected integer value");
        return Value::integer_value(schema.kind, source->as.i);
    case Kind::real:
        if (source->type != MZ_VALUE_FLOAT) throw Error("THR009", "expected double value");
        return Value::real_value(source->as.f);
    case Kind::string:
        return Value::string_value(string_of(source, "string value"));
    case Kind::binary: {
        return Value::binary_value(base64_decode(source));
    }
    case Kind::list:
    case Kind::set: {
        if (source->type != MZ_VALUE_ARRAY) throw Error("THR009", "list or set value must be an array");
        if (source->as.a.count > kMaxContainerItems) throw Error("THR010", "container item limit exceeded");
        std::vector<Value> items;
        items.reserve(source->as.a.count);
        for (std::size_t i = 0; i < source->as.a.count; ++i)
            items.push_back(value_from_mz(source->as.a.items[i], *schema.value, depth + 1));
        return Value::sequence_value(schema.kind, std::move(items));
    }
    case Kind::map: {
        if (source->type != MZ_VALUE_ARRAY)
            throw Error("THR009", "map value must be an array of [key, value] pairs");
        if (source->as.a.count > kMaxContainerItems) throw Error("THR010", "container item limit exceeded");
        std::vector<std::pair<Value, Value>> entries;
        entries.reserve(source->as.a.count);
        for (std::size_t i = 0; i < source->as.a.count; ++i) {
            const auto* pair = source->as.a.items[i];
            if (!pair || pair->type != MZ_VALUE_ARRAY || pair->as.a.count != 2)
                throw Error("THR009", "each map entry must be a two-element array");
            auto key = value_from_mz(pair->as.a.items[0], *schema.key, depth + 1);
            auto value = value_from_mz(pair->as.a.items[1], *schema.value, depth + 1);
            entries.emplace_back(std::move(key), std::move(value));
        }
        return Value::map_value(std::move(entries));
    }
    case Kind::structure: {
        if (source->type != MZ_VALUE_MAP) throw Error("THR009", "struct value must be a map");
        std::map<std::int16_t, Value> fields;
        for (const auto& field : schema.fields) {
            const auto* member = map_get(source, field.name.c_str());
            if (member) fields.emplace(field.id, value_from_mz(member, *field.type, depth + 1));
        }
        if (source->as.m.count != fields.size()) {
            for (std::size_t i = 0; i < source->as.m.count; ++i) {
                bool known = false;
                for (const auto& field : schema.fields) {
                    if (source->as.m.keys[i] &&
                        field.name == source->as.m.keys[i]) {
                        known = true;
                        break;
                    }
                }
                if (!known) throw Error("THR009", "struct value contains unknown field: " +
                                                  std::string(source->as.m.keys[i]
                                                      ? source->as.m.keys[i] : ""));
            }
        }
        return Value::structure_value(std::move(fields));
    }
    }
    throw Error("THR002", "unsupported Thrift type");
}

mz_value* value_to_mz(const Value& value, const Type& schema,
                      std::size_t depth);

mz_value* value_to_mz(const Value& value, const Type& schema,
                      std::size_t depth) {
    if (depth > kMaxDepth) throw Error("THR010", "value nesting limit exceeded");
    switch (schema.kind) {
    case Kind::boolean:
        return make_bool(value.boolean);
    case Kind::byte:
    case Kind::i16:
    case Kind::i32:
    case Kind::i64:
    case Kind::enumeration:
        return make_int(value.integer);
    case Kind::real: {
        auto* result = allocate_value(MZ_VALUE_FLOAT);
        if (result) result->as.f = value.real;
        return result;
    }
    case Kind::string:
        if (value.bytes.find('\0') != std::string::npos)
            throw Error("THR009", "Mozhi ABI strings cannot contain NUL bytes");
        return make_string(value.bytes.data(), value.bytes.size());
    case Kind::binary:
        {
            const auto encoded = base64_encode(value.bytes);
            return make_string(encoded.data(), encoded.size());
        }
    case Kind::list:
    case Kind::set: {
        auto* array = make_array();
        if (!array) return nullptr;
        for (const auto& item : value.items) {
            auto* converted = value_to_mz(item, *schema.value, depth + 1);
            if (!converted || !array_push(array, converted)) {
                free_value(converted);
                free_value(array);
                return nullptr;
            }
        }
        return array;
    }
    case Kind::map: {
        auto* array = make_array();
        if (!array) return nullptr;
        for (const auto& entry : value.entries) {
            auto* pair = make_array();
            auto* key = value_to_mz(entry.first, *schema.key, depth + 1);
            auto* item = value_to_mz(entry.second, *schema.value, depth + 1);
            if (!pair || !key || !item) {
                free_value(key);
                free_value(item);
                free_value(pair);
                free_value(array);
                return nullptr;
            }
            if (!array_push(pair, key)) {
                free_value(key);
                free_value(item);
                free_value(pair);
                free_value(array);
                return nullptr;
            }
            if (!array_push(pair, item)) {
                free_value(item);
                free_value(pair);
                free_value(array);
                return nullptr;
            }
            if (!array_push(array, pair)) {
                free_value(pair);
                free_value(array);
                return nullptr;
            }
        }
        return array;
    }
    case Kind::structure: {
        auto* map = make_map();
        if (!map) return nullptr;
        for (const auto& field : schema.fields) {
            const auto found = value.fields.find(field.id);
            if (found == value.fields.end()) continue;
            auto* member = value_to_mz(found->second, *field.type, depth + 1);
            if (!member || !map_set(map, field.name, member)) {
                free_value(member);
                free_value(map);
                return nullptr;
            }
        }
        return map;
    }
    }
    throw Error("THR002", "unsupported Thrift type");
}

Protocol protocol_from_arg(const mz_value* args, std::size_t argc,
                           std::size_t index) {
    if (argc <= index) return Protocol::binary;
    const auto name = string_of(argument(args, argc, index), "protocol");
    if (name == "binary") return Protocol::binary;
    if (name == "compact") return Protocol::compact;
    throw Error("THR006", "unsupported protocol: " + name);
}

mz_value* export_version(const mz_value*, std::size_t) {
    return make_string("0.1.0", 5);
}

mz_value* export_protocol(const mz_value* args, std::size_t argc) {
    if (argc != 1) throw Error("THR009", "protocol expects one protocol name");
    const auto protocol = protocol_from_arg(args, argc, 0);
    return make_string(protocol == Protocol::binary ? "binary" : "compact",
                       protocol == Protocol::binary ? 6 : 7);
}

mz_value* export_validate(const mz_value* args, std::size_t argc) {
    if (argc != 2) throw Error("THR009", "validate expects (value, schema)");
    const auto schema = schema_from_mz(argument(args, argc, 1));
    Limits limits;
    limits.max_bytes = kMaxPayloadBytes;
    limits.max_container_items = kMaxContainerItems;
    mozhi::thrift::validate_schema(schema, limits);
    const auto value = value_from_mz(argument(args, argc, 0), schema, 0);
    mozhi::thrift::validate(value, schema, limits);
    return make_bool(true);
}

mz_value* export_encode(const mz_value* args, std::size_t argc) {
    if (argc < 2 || argc > 3) throw Error("THR009", "encode expects (value, schema, protocol?)");
    const auto schema = schema_from_mz(argument(args, argc, 1));
    Limits limits;
    limits.max_bytes = kMaxPayloadBytes;
    limits.max_container_items = kMaxContainerItems;
    mozhi::thrift::validate_schema(schema, limits);
    const auto value = value_from_mz(argument(args, argc, 0), schema, 0);
    const auto protocol = protocol_from_arg(args, argc, 2);
    const auto bytes = mozhi::thrift::encode(value, schema, protocol, limits);
    std::string data;
    data.reserve(bytes.size());
    for (const auto byte : bytes) data.push_back(static_cast<char>(byte));
    const auto encoded = base64_encode(data);
    return make_string(encoded.data(), encoded.size());
}

mz_value* export_decode(const mz_value* args, std::size_t argc) {
    if (argc < 2 || argc > 3) throw Error("THR009", "decode expects (bytes, schema, protocol?)");
    const auto data = base64_decode(argument(args, argc, 0));
    std::vector<std::uint8_t> bytes(data.begin(), data.end());
    const auto schema = schema_from_mz(argument(args, argc, 1));
    Limits limits;
    limits.max_bytes = kMaxPayloadBytes;
    limits.max_container_items = kMaxContainerItems;
    mozhi::thrift::validate_schema(schema, limits);
    const auto protocol = protocol_from_arg(args, argc, 2);
    const auto value = mozhi::thrift::decode(bytes.data(), bytes.size(), schema, protocol, limits);
    auto* result = value_to_mz(value, schema, 0);
    if (!result) throw std::bad_alloc();
    return result;
}

mz_value* invoke(mz_value* (*function)(const mz_value*, std::size_t),
                 const mz_value* args, std::size_t argc) {
    try {
        auto* result = function(args, argc);
        if (!result) throw std::bad_alloc();
        return result;
    } catch (const Error& error) {
        return make_error(error.code() + ": " + error.what());
    } catch (const std::bad_alloc&) {
        return make_error("THR010: memory allocation failed");
    } catch (const std::exception& error) {
        return make_error(std::string("THR007: ") + error.what());
    } catch (...) {
        return make_error("THR007: unknown native failure");
    }
}

mz_value* call_version(const mz_value* args, std::size_t argc) {
    return invoke(export_version, args, argc);
}
mz_value* call_protocol(const mz_value* args, std::size_t argc) {
    return invoke(export_protocol, args, argc);
}
mz_value* call_validate(const mz_value* args, std::size_t argc) {
    return invoke(export_validate, args, argc);
}
mz_value* call_encode(const mz_value* args, std::size_t argc) {
    return invoke(export_encode, args, argc);
}
mz_value* call_decode(const mz_value* args, std::size_t argc) {
    return invoke(export_decode, args, argc);
}

const mz_export exports[] = {
    {"version", 0, call_version},
    {"protocol", 1, call_protocol},
    {"validate", 2, call_validate},
    {"encode", 2, call_encode},
    {"decode", 2, call_decode},
};

const mz_module_desc descriptor = {
    "mozhi-thrift",
    "0.1.0",
    MZX_ABI_VERSION,
    sizeof(exports) / sizeof(exports[0]),
    exports,
};

} // namespace

extern "C" const mz_module_desc* mz_module_init(void) {
    return &descriptor;
}

extern "C" void mz_value_free(mz_value* value) {
    free_value(value);
}

extern "C" void mz_module_shutdown(void) {}
