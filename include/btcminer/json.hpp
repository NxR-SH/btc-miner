#pragma once

// Minimal JSON parser (Stratum V1 is JSON-RPC over TCP, newline delimited).
// Only parsing is implemented — requests are built with plain string formatting.

#include <map>
#include <string>
#include <vector>

namespace btcminer::json {

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<Value>;
    using Object = std::map<std::string, Value>;

    Value() = default;
    explicit Value(bool b);
    explicit Value(double n);
    explicit Value(std::string s);
    explicit Value(Array a);
    explicit Value(Object o);

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    bool as_bool(bool fallback = false) const;
    double as_number(double fallback = 0.0) const;
    int64_t as_int(int64_t fallback = 0) const;
    const std::string& as_string() const;   // empty string if not a string
    const Array& as_array() const;          // empty array if not an array
    const Object& as_object() const;        // empty object if not an object

    // Object access; returns a shared null value when missing / not an object.
    const Value& operator[](const std::string& key) const;
    bool has(const std::string& key) const;

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    Array array_;
    Object object_;
};

// Parses a full JSON document. On error returns a null Value and, if `ok` is
// provided, sets it to false.
Value parse(const std::string& text, bool* ok = nullptr);

}  // namespace btcminer::json
