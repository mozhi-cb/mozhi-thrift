#ifndef MOZHI_THRIFT_HPP
#define MOZHI_THRIFT_HPP

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mozhi::thrift {

enum class Kind {
    boolean,
    byte,
    i16,
    i32,
    i64,
    real,
    string,
    binary,
    list,
    set,
    map,
    structure,
    enumeration
};

struct Type;

struct Field {
    std::int16_t id;
    std::string name;
    std::shared_ptr<Type> type;
    bool required = false;
};

struct Type {
    Kind kind;
    std::string name;
    std::shared_ptr<Type> key;
    std::shared_ptr<Type> value;
    std::vector<Field> fields;
};

struct Value {
    Kind kind;
    bool boolean = false;
    std::int64_t integer = 0;
    double real = 0;
    std::string bytes;
    std::vector<Value> items;
    std::vector<std::pair<Value, Value>> entries;
    std::map<std::int16_t, Value> fields;

    static Value boolean_value(bool value);
    static Value integer_value(Kind kind, std::int64_t value);
    static Value real_value(double value);
    static Value string_value(std::string value);
    static Value binary_value(std::string value);
    static Value sequence_value(Kind kind, std::vector<Value> values);
    static Value map_value(std::vector<std::pair<Value, Value>> values);
    static Value structure_value(std::map<std::int16_t, Value> values);
};

enum class Protocol { binary, compact };

struct Limits {
    std::size_t max_bytes = 64 * 1024 * 1024;
    std::size_t max_container_items = 1'000'000;
    std::size_t max_depth = 64;
};

class Error : public std::runtime_error {
public:
    Error(std::string code, std::string message);
    const std::string& code() const noexcept;

private:
    std::string code_;
};

void validate(const Value& value, const Type& schema,
              const Limits& limits = {});
void validate_schema(const Type& schema, const Limits& limits = {});
std::vector<std::uint8_t> encode(const Value& value, const Type& schema,
                                 Protocol protocol,
                                 const Limits& limits = {});
Value decode(const std::uint8_t* data, std::size_t size, const Type& schema,
             Protocol protocol, const Limits& limits = {});

} // namespace mozhi::thrift

#endif
