#pragma once

// A deliberately tiny JSON reader for rig presets and artwork layouts, so this module builds
// offline with no dependencies. Replace with nlohmann/json when it lands (design doc, M4).

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace freestudio::rig::json {

struct Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value, std::less<>>;

struct Value {
    std::variant<std::nullptr_t, bool, double, std::string, std::shared_ptr<Array>, std::shared_ptr<Object>> v;

    [[nodiscard]] bool isObject() const { return std::holds_alternative<std::shared_ptr<Object>>(v); }
    [[nodiscard]] bool isArray() const { return std::holds_alternative<std::shared_ptr<Array>>(v); }
    [[nodiscard]] const Object* object() const { return isObject() ? std::get<std::shared_ptr<Object>>(v).get() : nullptr; }
    [[nodiscard]] const Array* array() const { return isArray() ? std::get<std::shared_ptr<Array>>(v).get() : nullptr; }
    [[nodiscard]] std::optional<double> number() const;
    [[nodiscard]] std::optional<std::string_view> string() const;
    [[nodiscard]] std::optional<bool> boolean() const;
    /// Member lookup; returns nullptr if this is not an object or the key is missing.
    [[nodiscard]] const Value* get(std::string_view key) const;
};

/// Parses a complete JSON document. On failure returns nullopt and fills `error`.
std::optional<Value> parse(std::string_view text, std::string* error = nullptr);

/// Escapes a string for output inside double quotes.
std::string escape(std::string_view s);

} // namespace freestudio::rig::json
