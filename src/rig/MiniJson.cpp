#include "freestudio/rig/MiniJson.hpp"

#include <cctype>
#include <charconv>
#include <cstdio>

namespace freestudio::rig::json {

std::optional<double> Value::number() const
{
    if (auto* d = std::get_if<double>(&v)) return *d;
    return std::nullopt;
}
std::optional<std::string_view> Value::string() const
{
    if (auto* s = std::get_if<std::string>(&v)) return std::string_view(*s);
    return std::nullopt;
}
std::optional<bool> Value::boolean() const
{
    if (auto* b = std::get_if<bool>(&v)) return *b;
    return std::nullopt;
}
const Value* Value::get(std::string_view key) const
{
    const auto* o = object();
    if (!o) return nullptr;
    auto it = o->find(key);
    return it == o->end() ? nullptr : &it->second;
}

namespace {

class Parser {
public:
    explicit Parser(std::string_view s) : s_(s) {}

    std::optional<Value> document(std::string* error)
    {
        auto v = value(0);
        ws();
        if (v && pos_ != s_.size()) fail("trailing characters");
        if (!v || !err_.empty()) {
            if (error) *error = err_ + " at offset " + std::to_string(pos_);
            return std::nullopt;
        }
        return v;
    }

private:
    static constexpr int kMaxDepth = 64;

    void fail(const char* msg) { if (err_.empty()) err_ = msg; }
    void ws() { while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_; }
    bool eat(char c) { ws(); if (pos_ < s_.size() && s_[pos_] == c) { ++pos_; return true; } return false; }
    bool literal(std::string_view w) { if (s_.substr(pos_, w.size()) == w) { pos_ += w.size(); return true; } return false; }

    std::optional<Value> value(int depth)
    {
        if (depth > kMaxDepth) { fail("nesting too deep"); return std::nullopt; }
        ws();
        if (pos_ >= s_.size()) { fail("unexpected end"); return std::nullopt; }
        const char c = s_[pos_];
        if (c == '{') return objectValue(depth);
        if (c == '[') return arrayValue(depth);
        if (c == '"') { auto s = str(); if (!s) return std::nullopt; return Value{std::move(*s)}; }
        if (literal("true")) return Value{true};
        if (literal("false")) return Value{false};
        if (literal("null")) return Value{nullptr};
        double d = 0;
        auto [p, ec] = std::from_chars(s_.data() + pos_, s_.data() + s_.size(), d);
        if (ec != std::errc()) { fail("bad value"); return std::nullopt; }
        pos_ = static_cast<std::size_t>(p - s_.data());
        return Value{d};
    }

    std::optional<std::string> str()
    {
        if (!eat('"')) { fail("expected string"); return std::nullopt; }
        std::string out;
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return out;
            if (c != '\\') { out += c; continue; }
            if (pos_ >= s_.size()) break;
            char e = s_[pos_++];
            switch (e) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                if (pos_ + 4 > s_.size()) { fail("bad escape"); return std::nullopt; }
                unsigned cp = 0;
                std::from_chars(s_.data() + pos_, s_.data() + pos_ + 4, cp, 16);
                pos_ += 4;
                // Basic Multilingual Plane only, encoded as UTF-8.
                if (cp < 0x80) out += static_cast<char>(cp);
                else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
                else { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
                break;
            }
            default: out += e; break;
            }
        }
        fail("unterminated string");
        return std::nullopt;
    }

    std::optional<Value> arrayValue(int depth)
    {
        eat('[');
        auto arr = std::make_shared<Array>();
        if (eat(']')) return Value{arr};
        do {
            auto v = value(depth + 1);
            if (!v) return std::nullopt;
            arr->push_back(std::move(*v));
        } while (eat(','));
        if (!eat(']')) { fail("expected ]"); return std::nullopt; }
        return Value{arr};
    }

    std::optional<Value> objectValue(int depth)
    {
        eat('{');
        auto obj = std::make_shared<Object>();
        if (eat('}')) return Value{obj};
        do {
            ws();
            auto k = str();
            if (!k) return std::nullopt;
            if (!eat(':')) { fail("expected :"); return std::nullopt; }
            auto v = value(depth + 1);
            if (!v) return std::nullopt;
            (*obj)[std::move(*k)] = std::move(*v);
        } while (eat(','));
        if (!eat('}')) { fail("expected }"); return std::nullopt; }
        return Value{obj};
    }

    std::string_view s_;
    std::size_t pos_ = 0;
    std::string err_;
};

} // namespace

std::optional<Value> parse(std::string_view text, std::string* error) { return Parser(text).document(error); }

std::string escape(std::string_view s)
{
    std::string out;
    for (char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out;
}

} // namespace freestudio::rig::json
