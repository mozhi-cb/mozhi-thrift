#include "mzx_abi.h"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

namespace {

mz_value* value(mz_type type) {
    auto* out = static_cast<mz_value*>(std::calloc(1, sizeof(mz_value)));
    assert(out);
    out->type = type;
    return out;
}

mz_value* integer(long long number) {
    auto* out = value(MZ_VALUE_INT);
    out->as.i = number;
    return out;
}

mz_value* boolean(bool state) {
    auto* out = value(MZ_VALUE_BOOL);
    out->as.b = state ? 1 : 0;
    return out;
}

mz_value* string(const std::string& text) {
    auto* out = value(MZ_VALUE_STRING);
    auto* copy = static_cast<char*>(std::malloc(text.size() + 1));
    assert(copy);
    std::memcpy(copy, text.c_str(), text.size() + 1);
    out->as.s.ptr = copy;
    out->as.s.len = text.size();
    return out;
}

mz_value* array() { return value(MZ_VALUE_ARRAY); }
mz_value* map() { return value(MZ_VALUE_MAP); }

void push(mz_value* target, mz_value* item) {
    auto** grown = static_cast<mz_value**>(
        std::realloc(target->as.a.items,
                     (target->as.a.count + 1) * sizeof(mz_value*)));
    assert(grown);
    target->as.a.items = grown;
    target->as.a.items[target->as.a.count++] = item;
}

void set(mz_value* target, const char* key, mz_value* item) {
    auto* key_copy = static_cast<char*>(std::malloc(std::strlen(key) + 1));
    assert(key_copy);
    std::strcpy(key_copy, key);
    auto** keys = static_cast<const char**>(
        std::realloc(const_cast<char**>(target->as.m.keys),
                     (target->as.m.count + 1) * sizeof(char*)));
    assert(keys);
    target->as.m.keys = keys;
    auto** values = static_cast<mz_value**>(
        std::realloc(target->as.m.values,
                     (target->as.m.count + 1) * sizeof(mz_value*)));
    assert(values);
    target->as.m.values = values;
    target->as.m.keys[target->as.m.count] = key_copy;
    target->as.m.values[target->as.m.count++] = item;
}

mz_value* field(long long id, const char* name, const char* type, bool required) {
    auto* out = map();
    set(out, "id", integer(id));
    set(out, "name", string(name));
    set(out, "type", string(type));
    set(out, "required", boolean(required));
    return out;
}

mz_value* schema() {
    auto* fields = array();
    push(fields, field(1, "name", "string", true));
    push(fields, field(2, "age", "i32", false));
    auto* out = map();
    set(out, "name", string("User"));
    set(out, "fields", fields);
    return out;
}

mz_value* user_value() {
    auto* out = map();
    set(out, "name", string("Crossberry"));
    set(out, "age", integer(25));
    return out;
}

mz_value* args(std::initializer_list<mz_value*> values) {
    auto* out = array();
    for (auto* item : values) push(out, item);
    return out;
}

const mz_export* find_export(const mz_module_desc* desc, const char* name) {
    for (std::size_t i = 0; i < desc->export_count; ++i) {
        if (std::strcmp(desc->exports[i].name, name) == 0) return &desc->exports[i];
    }
    return nullptr;
}

} // namespace

int main() {
    const auto* desc = mz_module_init();
    assert(desc && std::strcmp(desc->name, "mozhi-thrift") == 0);
    assert(desc->abi == MZX_ABI_VERSION);

    const auto* version = find_export(desc, "version");
    const auto* encode = find_export(desc, "encode");
    const auto* decode = find_export(desc, "decode");
    assert(version && encode && decode);

    auto* version_args = args({});
    auto* version_value = version->fn(version_args, 0);
    mz_value_free(version_args);
    assert(version_value && version_value->type == MZ_VALUE_STRING);
    assert(std::string(version_value->as.s.ptr, version_value->as.s.len) == "0.1.0");
    mz_value_free(version_value);

    auto* encode_args = args({user_value(), schema(), string("compact")});
    auto* encoded = encode->fn(encode_args, 3);
    mz_value_free(encode_args);
    assert(encoded && encoded->type == MZ_VALUE_STRING);
    const std::string wire(encoded->as.s.ptr, encoded->as.s.len);

    auto* decode_args = args({string(wire), schema(), string("compact")});
    auto* decoded = decode->fn(decode_args, 3);
    mz_value_free(decode_args);
    assert(decoded && decoded->type == MZ_VALUE_MAP);
    assert(decoded->as.m.count == 2);
    assert(std::strcmp(decoded->as.m.keys[0], "name") == 0);
    assert(std::string(decoded->as.m.values[0]->as.s.ptr,
                       decoded->as.m.values[0]->as.s.len) == "Crossberry");
    assert(std::strcmp(decoded->as.m.keys[1], "age") == 0);
    assert(decoded->as.m.values[1]->as.i == 25);
    mz_value_free(encoded);
    mz_value_free(decoded);

    auto* binary_fields = array();
    push(binary_fields, field(1, "payload", "binary", false));
    auto* binary_schema = map();
    set(binary_schema, "name", string("Payload"));
    set(binary_schema, "fields", binary_fields);
    auto* binary_value = map();
    set(binary_value, "payload", string("YQBi"));
    auto* binary_args = args({binary_value, binary_schema, string("binary")});
    auto* binary_encoded = encode->fn(binary_args, 3);
    mz_value_free(binary_args);
    assert(binary_encoded && binary_encoded->type == MZ_VALUE_STRING);
    auto* decode_binary_fields = array();
    push(decode_binary_fields, field(1, "payload", "binary", false));
    auto* decode_binary_schema = map();
    set(decode_binary_schema, "name", string("Payload"));
    set(decode_binary_schema, "fields", decode_binary_fields);
    auto* binary_decode_args = args({
        string(std::string(binary_encoded->as.s.ptr, binary_encoded->as.s.len)),
        decode_binary_schema,
        string("binary"),
    });
    mz_value_free(binary_encoded);
    auto* binary_decoded = decode->fn(binary_decode_args, 3);
    mz_value_free(binary_decode_args);
    assert(binary_decoded && binary_decoded->type == MZ_VALUE_MAP);
    assert(binary_decoded->as.m.count == 1);
    assert(std::string(binary_decoded->as.m.values[0]->as.s.ptr,
                       binary_decoded->as.m.values[0]->as.s.len) == "YQBi");
    mz_value_free(binary_decoded);

    const auto* protocol = find_export(desc, "protocol");
    auto* protocol_args = args({string("json")});
    auto* bad_protocol = protocol->fn(protocol_args, 1);
    mz_value_free(protocol_args);
    assert(bad_protocol && bad_protocol->type == MZ_VALUE_ERROR);
    assert(std::strncmp(bad_protocol->as.e.message, "THR006:", 7) == 0);
    mz_value_free(bad_protocol);

    auto* bad_base64_args = args({string("!!!!"), schema(), string("binary")});
    auto* bad_base64 = decode->fn(bad_base64_args, 3);
    mz_value_free(bad_base64_args);
    assert(bad_base64 && bad_base64->type == MZ_VALUE_ERROR);
    assert(std::strncmp(bad_base64->as.e.message, "THR005:", 7) == 0);
    mz_value_free(bad_base64);

    std::cout << "MZX ABI tests passed\n";
}
