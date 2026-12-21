#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace freestudio::midi::json {

/// Minimal JSON value, just enough for controller profiles and MIDI maps.
/// Placeholder: the design moves the project to nlohmann/json in milestone 4,
/// and this file should go away then. Never used on the audio thread.
class Value {
public:
    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;  // keeps key order for readable diffs

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool b) : v_(b) {}
    Value(int n) : v_(static_cast<double>(n)) {}
    Value(double n) : v_(n) {}
    Value(const char* s) : v_(std::string(s)) {}
    Value(std::string s) : v_(std::move(s)) {}
    Value(Array a) : v_(std::move(a)) {}
    Value(Object o) : v_(std::move(o)) {}

    [[nodiscard]] bool isNull() const { return std::holds_alternative<std::monostate>(v_); }
    [[nodiscard]] bool isBool() const { return std::holds_alternative<bool>(v_); }
    [[nodiscard]] bool isNumber() const { return std::holds_alternative<double>(v_); }
    [[nodiscard]] bool isString() const { return std::holds_alternative<std::string>(v_); }
    [[nodiscard]] bool isArray() const { return std::holds_alternative<Array>(v_); }
    [[nodiscard]] bool isObject() const { return std::holds_alternative<Object>(v_); }

    [[nodiscard]] bool asBool(bool def = false) const { return isBool() ? std::get<bool>(v_) : def; }
    [[nodiscard]] double asNumber(double def = 0.0) const { return isNumber() ? std::get<double>(v_) : def; }
    [[nodiscard]] int asInt(int def = 0) const { return isNumber() ? static_cast<int>(std::get<double>(v_)) : def; }
    [[nodiscard]] std::string asString(std::string def = {}) const
    {
        return isString() ? std::get<std::string>(v_) : def;
    }
    [[nodiscard]] const Array& asArray() const;
    [[nodiscard]] const Object& asObject() const;
    Array& array();     // converts to an empty array if not one
    Object& object();   // converts to an empty object if not one

    /// Object member lookup; returns a null value when missing.
    [[nodiscard]] const Value& operator[](std::string_view key) const;
    /// Set or replace an object member.
    Value& set(std::string key, Value value);

    [[nodiscard]] std::string dump(int indent = 2) const;

private:
    void dumpTo(std::string& out, int indent, int depth) const;
    std::variant<std::monostate, bool, double, std::string, Array, Object> v_;
};

struct ParseError {
    std::size_t offset = 0;
    std::string message;
};

/// Parses strict JSON (no comments, no trailing commas). Returns nullopt and fills `err` on failure.
std::optional<Value> parse(std::string_view text, ParseError* err = nullptr);

} // namespace freestudio::midi::json
