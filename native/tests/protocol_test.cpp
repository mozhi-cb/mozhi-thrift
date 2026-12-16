#include "thrift.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <functional>
#include <vector>

using namespace mozhi::thrift;

namespace {

Type scalar(Kind kind) {
    Type type{};
    type.kind = kind;
    return type;
}

Type list_of(Kind kind) {
    Type type = scalar(Kind::list);
    type.value = std::make_shared<Type>(scalar(kind));
    return type;
}

Type map_of(Kind key, Kind value) {
    Type type = scalar(Kind::map);
    type.key = std::make_shared<Type>(scalar(key));
    type.value = std::make_shared<Type>(scalar(value));
    return type;
}

Type struct_with(std::int16_t id, const char* name, Type field_type,
                 bool required = false) {
    Type schema = scalar(Kind::structure);
    schema.fields = {{id, name, std::make_shared<Type>(std::move(field_type)), required}};
    return schema;
}

Type fixture_schema() {
    Type schema = scalar(Kind::structure);
    schema.name = "User";
    schema.fields = {
        {1, "name", std::make_shared<Type>(scalar(Kind::string)), true},
        {2, "age", std::make_shared<Type>(scalar(Kind::i32)), false},
    };
    return schema;
}

Value fixture_value() {
    return Value::structure_value({
        {1, Value::string_value("A")},
        {2, Value::integer_value(Kind::i32, 42)},
    });
}

void check_wire_fixture(Protocol protocol, const std::vector<std::uint8_t>& expected) {
    const auto schema = fixture_schema();
    const auto value = fixture_value();
    assert(encode(value, schema, protocol) == expected);
    const auto decoded = decode(expected.data(), expected.size(), schema, protocol);
    assert(decoded.fields.at(1).bytes == "A");
    assert(decoded.fields.at(2).integer == 42);
}

Type full_schema() {
    Type inner = scalar(Kind::structure);
    inner.name = "Inner";
    inner.fields = {
        {1, "label", std::make_shared<Type>(scalar(Kind::string)), true},
    };

    Type schema = scalar(Kind::structure);
    schema.name = "AllTypes";
    schema.fields = {
        {1, "bool", std::make_shared<Type>(scalar(Kind::boolean))},
        {2, "byte", std::make_shared<Type>(scalar(Kind::byte))},
        {3, "i16", std::make_shared<Type>(scalar(Kind::i16))},
        {4, "i32", std::make_shared<Type>(scalar(Kind::i32))},
        {5, "i64", std::make_shared<Type>(scalar(Kind::i64))},
        {6, "double", std::make_shared<Type>(scalar(Kind::real))},
        {7, "string", std::make_shared<Type>(scalar(Kind::string))},
        {8, "binary", std::make_shared<Type>(scalar(Kind::binary))},
        {9, "list", std::make_shared<Type>(list_of(Kind::i32))},
        {10, "set", std::make_shared<Type>(list_of(Kind::string))},
        {11, "map", std::make_shared<Type>(map_of(Kind::string, Kind::i64))},
        {12, "struct", std::make_shared<Type>(inner)},
        {13, "enum", std::make_shared<Type>(scalar(Kind::enumeration))},
    };
    schema.fields[9].type->kind = Kind::set;
    return schema;
}

Value full_value() {
    return Value::structure_value({
        {1, Value::boolean_value(true)},
        {2, Value::integer_value(Kind::byte, -128)},
        {3, Value::integer_value(Kind::i16, -32768)},
        {4, Value::integer_value(Kind::i32, std::numeric_limits<std::int32_t>::max())},
        {5, Value::integer_value(Kind::i64, std::numeric_limits<std::int64_t>::min())},
        {6, Value::real_value(3.125)},
        {7, Value::string_value("snowman \xe2\x98\x83")},
        {8, Value::binary_value(std::string("a\0b", 3))},
        {9, Value::sequence_value(Kind::list, {
            Value::integer_value(Kind::i32, -1),
            Value::integer_value(Kind::i32, 0),
            Value::integer_value(Kind::i32, 300),
        })},
        {10, Value::sequence_value(Kind::set, {
            Value::string_value("x"), Value::string_value("y"),
        })},
        {11, Value::map_value({
            {Value::string_value("zero"), Value::integer_value(Kind::i64, 0)},
            {Value::string_value("negative"), Value::integer_value(Kind::i64, -99)},
        })},
        {12, Value::structure_value({
            {1, Value::string_value("nested")},
        })},
        {13, Value::integer_value(Kind::enumeration, 7)},
    });
}

void expect_error(const std::string& code, const std::function<void()>& operation) {
    try {
        operation();
        assert(false && "expected a Thrift error");
    } catch (const Error& error) {
        assert(error.code() == code);
    }
}

void test_unknown_fields() {
    const auto schema = fixture_schema();
    const std::vector<std::uint8_t> binary = {
        8, 0, 3, 0, 0, 0, 99,
        11, 0, 1, 0, 0, 0, 1, 'A',
        0,
    };
    auto decoded = decode(binary.data(), binary.size(), schema, Protocol::binary);
    assert(decoded.fields.at(1).bytes == "A");

    const std::vector<std::uint8_t> compact = {
        0x39, 0x21, 0x01, 0x02,
        0x08, 0x02, 0x01, 'A',
        0,
    };
    decoded = decode(compact.data(), compact.size(), schema, Protocol::compact);
    assert(decoded.fields.at(1).bytes == "A");
}

void test_errors_and_limits() {
    auto schema = fixture_schema();
    auto value = Value::structure_value({
        {2, Value::integer_value(Kind::i32, 1)},
    });
    expect_error("THR004", [&] { validate(value, schema); });

    value = Value::structure_value({
        {1, Value::string_value("A")},
        {2, Value::integer_value(Kind::i32, 1)},
        {3, Value::boolean_value(true)},
    });
    expect_error("THR009", [&] { validate(value, schema); });

    value = fixture_value();
    Limits tiny;
    tiny.max_bytes = 2;
    expect_error("THR010", [&] { encode(value, schema, Protocol::binary, tiny); });

    const std::uint8_t truncated[] = {11, 0, 1, 0, 0};
    expect_error("THR008", [&] {
        decode(truncated, sizeof(truncated), schema, Protocol::binary);
    });

    const std::uint8_t bad_varint[] = {0x15, 0xff, 0xff, 0xff, 0xff, 0xff,
                                       0xff, 0xff, 0xff, 0xff, 0x02, 0};
    auto i32_schema = struct_with(1, "number", scalar(Kind::i32));
    expect_error("THR008", [&] {
        decode(bad_varint, sizeof(bad_varint), i32_schema, Protocol::compact);
    });

    auto trailing = encode(fixture_value(), schema, Protocol::binary);
    trailing.push_back(0);
    expect_error("THR008", [&] {
        decode(trailing.data(), trailing.size(), schema, Protocol::binary);
    });

    Type invalid_id_schema = struct_with(0, "zero", scalar(Kind::i32));
    expect_error("THR003", [&] {
        validate(Value::structure_value({}), invalid_id_schema);
    });

    const std::uint8_t zero_id[] = {8, 0, 0, 0, 0, 0, 0};
    expect_error("THR003", [&] {
        decode(zero_id, sizeof(zero_id), i32_schema, Protocol::binary);
    });

    auto utf8_schema = struct_with(1, "text", scalar(Kind::string));
    auto invalid_utf8 = Value::structure_value({
        {1, Value::string_value(std::string("\xc0\x80", 2))},
    });
    expect_error("THR009", [&] { validate(invalid_utf8, utf8_schema); });

    Type containers = scalar(Kind::structure);
    containers.fields = {
        {1, "items", std::make_shared<Type>(list_of(Kind::i32))},
        {2, "lookup", std::make_shared<Type>(map_of(Kind::string, Kind::i64))},
    };
    containers.fields[1].type->kind = Kind::map;
    const auto empty_containers = Value::structure_value({
        {1, Value::sequence_value(Kind::list, {})},
        {2, Value::map_value({})},
    });
    for (const auto protocol : {Protocol::binary, Protocol::compact}) {
        const auto bytes = encode(empty_containers, containers, protocol);
        const auto decoded = decode(bytes.data(), bytes.size(), containers, protocol);
        assert(decoded.fields.at(1).items.empty());
        assert(decoded.fields.at(2).entries.empty());
    }

    auto binary_schema = struct_with(1, "payload", scalar(Kind::binary));
    const std::string payload(1024 * 1024, '\xa5');
    const auto large_value = Value::structure_value({
        {1, Value::binary_value(payload)},
    });
    const auto large_bytes = encode(large_value, binary_schema, Protocol::compact);
    const auto large_decoded = decode(large_bytes.data(), large_bytes.size(),
                                      binary_schema, Protocol::compact);
    assert(large_decoded.fields.at(1).bytes == payload);
}

} // namespace

int main() {
    check_wire_fixture(Protocol::binary, {
        11, 0, 1, 0, 0, 0, 1, 'A',
        8, 0, 2, 0, 0, 0, 42,
        0,
    });
    check_wire_fixture(Protocol::compact, {
        0x18, 1, 'A',
        0x15, 0x54,
        0,
    });

    const auto schema = full_schema();
    const auto value = full_value();
    for (const auto protocol : {Protocol::binary, Protocol::compact}) {
        const auto bytes = encode(value, schema, protocol);
        const auto decoded = decode(bytes.data(), bytes.size(), schema, protocol);
        assert(decoded.fields.at(1).boolean);
        assert(decoded.fields.at(2).integer == -128);
        assert(decoded.fields.at(3).integer == -32768);
        assert(decoded.fields.at(4).integer == std::numeric_limits<std::int32_t>::max());
        assert(decoded.fields.at(5).integer == std::numeric_limits<std::int64_t>::min());
        assert(decoded.fields.at(6).real == 3.125);
        assert(decoded.fields.at(7).bytes == "snowman \xe2\x98\x83");
        assert(decoded.fields.at(8).bytes == std::string("a\0b", 3));
        assert(decoded.fields.at(9).items.size() == 3);
        assert(decoded.fields.at(10).items.size() == 2);
        assert(decoded.fields.at(11).entries.size() == 2);
        assert(decoded.fields.at(12).fields.at(1).bytes == "nested");
        assert(decoded.fields.at(13).integer == 7);
    }

    test_unknown_fields();
    test_errors_and_limits();
    std::cout << "native protocol tests passed\n";
}
