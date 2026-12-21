#include "freestudio/midi/Json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace freestudio::midi::json {

namespace {
const Value kNull{};
const Value::Array kEmptyArray{};
const Value::Object kEmptyObject{};

class Parser {
public:
    explicit Parser(std::string_view s) : s_(s) {}

    std::optional<Value> run(ParseError* err)
    {
        auto v = value(0);
        ws();
        if (v && i_ != s_.size())
            fail("trailing characters");
        if (!error_.empty()) {
            if (err)
                *err = {i_, error_};
            return std::nullopt;
        }
        return v;
    }

private:
    static constexpr int kMaxDepth = 64;

    void ws()
    {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r'))
            ++i_;
    }
    bool fail(const char* msg)
    {
        if (error_.empty())
            error_ = msg;
        return false;
    }
    bool lit(std::string_view w)
    {
        if (s_.substr(i_, w.size()) != w)
            return fail("unexpected token");
        i_ += w.size();
        return true;
    }

    std::optional<Value> value(int depth)
    {
        if (depth > kMaxDepth) { fail("nesting too deep"); return std::nullopt; }
        ws();
        if (i_ >= s_.size()) { fail("unexpected end"); return std::nullopt; }
        const char c = s_[i_];
        if (c == '{') return object(depth);
        if (c == '[') return array(depth);
        if (c == '"') { auto s = string(); if (!s) return std::nullopt; return Value(std::move(*s)); }
        if (c == 't') { if (!lit("true")) return std::nullopt; return Value(true); }
        if (c == 'f') { if (!lit("false")) return std::nullopt; return Value(false); }
        if (c == 'n') { if (!lit("null")) return std::nullopt; return Value(nullptr); }
        return number();
    }

    std::optional<Value> number()
    {
        const auto start = i_;
        if (i_ < s_.size() && s_[i_] == '-') ++i_;
        auto digits = [&] { auto b = i_; while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_; return i_ - b; };
        if (digits() == 0) { fail("invalid number"); return std::nullopt; }
        if (i_ < s_.size() && s_[i_] == '.') { ++i_; if (digits() == 0) { fail("invalid number"); return std::nullopt; } }
        if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
            ++i_;
            if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-')) ++i_;
            if (digits() == 0) { fail("invalid number"); return std::nullopt; }
        }
        const std::string tmp(s_.substr(start, i_ - start));
        return Value(std::strtod(tmp.c_str(), nullptr));
    }

    static void putUtf8(std::string& out, unsigned cp)
    {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool hex4(unsigned& cp)
    {
        if (i_ + 4 > s_.size()) return fail("bad escape");
        cp = 0;
        for (int k = 0; k < 4; ++k) {
            const char h = s_[i_++];
            cp <<= 4;
            if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
            else return fail("bad escape");
        }
        return true;
    }

    std::optional<std::string> string()
    {
        ++i_; // opening quote
        std::string out;
        while (i_ < s_.size()) {
            const char c = s_[i_++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) { fail("control character in string"); return std::nullopt; }
            if (c != '\\') { out += c; continue; }
            if (i_ >= s_.size()) break;
            const char e = s_[i_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned cp = 0;
                if (!hex4(cp)) return std::nullopt;
                if (cp >= 0xD800 && cp < 0xDC00 && s_.substr(i_, 2) == "\\u") {
                    i_ += 2;
                    unsigned lo = 0;
                    if (!hex4(lo)) return std::nullopt;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                putUtf8(out, cp);
                break;
            }
            default: fail("bad escape"); return std::nullopt;
            }
        }
        fail("unterminated string");
        return std::nullopt;
    }

    std::optional<Value> array(int depth)
    {
        ++i_;
        Value::Array a;
        ws();
        if (i_ < s_.size() && s_[i_] == ']') { ++i_; return Value(std::move(a)); }
        for (;;) {
            auto v = value(depth + 1);
            if (!v) return std::nullopt;
            a.push_back(std::move(*v));
            ws();
            if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
            if (i_ < s_.size() && s_[i_] == ']') { ++i_; return Value(std::move(a)); }
            fail("expected , or ]");
            return std::nullopt;
        }
    }

    std::optional<Value> object(int depth)
    {
        ++i_;
        Value::Object o;
        ws();
        if (i_ < s_.size() && s_[i_] == '}') { ++i_; return Value(std::move(o)); }
        for (;;) {
            ws();
            if (i_ >= s_.size() || s_[i_] != '"') { fail("expected key"); return std::nullopt; }
            auto k = string();
            if (!k) return std::nullopt;
            ws();
            if (i_ >= s_.size() || s_[i_] != ':') { fail("expected :"); return std::nullopt; }
            ++i_;
            auto v = value(depth + 1);
            if (!v) return std::nullopt;
            o.emplace_back(std::move(*k), std::move(*v));
            ws();
            if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
            if (i_ < s_.size() && s_[i_] == '}') { ++i_; return Value(std::move(o)); }
            fail("expected , or }");
            return std::nullopt;
        }
    }

    std::string_view s_;
    std::size_t i_ = 0;
    std::string error_;
};

void escapeTo(std::string& out, const std::string& s)
{
    out += '"';
    for (const char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    out += '"';
}
} // namespace

const Value::Array& Value::asArray() const { return isArray() ? std::get<Array>(v_) : kEmptyArray; }
const Value::Object& Value::asObject() const { return isObject() ? std::get<Object>(v_) : kEmptyObject; }

Value::Array& Value::array()
{
    if (!isArray()) v_ = Array{};
    return std::get<Array>(v_);
}

Value::Object& Value::object()
{
    if (!isObject()) v_ = Object{};
    return std::get<Object>(v_);
}

const Value& Value::operator[](std::string_view key) const
{
    for (const auto& [k, v] : asObject())
        if (k == key) return v;
    return kNull;
}

Value& Value::set(std::string key, Value value)
{
    auto& o = object();
    for (auto& [k, v] : o)
        if (k == key) { v = std::move(value); return v; }
    o.emplace_back(std::move(key), std::move(value));
    return o.back().second;
}

std::string Value::dump(int indent) const
{
    std::string out;
    dumpTo(out, indent, 0);
    if (indent > 0) out += '\n';
    return out;
}

void Value::dumpTo(std::string& out, int indent, int depth) const
{
    auto nl = [&](int d) {
        if (indent <= 0) return;
        out += '\n';
        out.append(static_cast<std::size_t>(indent * d), ' ');
    };
    // Short arrays of scalars stay on one line: note lists read better that way.
    auto isScalarArray = [](const Array& a) {
        for (const auto& v : a) if (v.isArray() || v.isObject()) return false;
        return true;
    };
    if (isNull()) out += "null";
    else if (isBool()) out += asBool() ? "true" : "false";
    else if (isNumber()) {
        const double d = asNumber();
        char buf[32];
        if (std::floor(d) == d && std::fabs(d) < 1e15) std::snprintf(buf, sizeof buf, "%.0f", d);
        else std::snprintf(buf, sizeof buf, "%.17g", d);
        out += buf;
    } else if (isString()) escapeTo(out, std::get<std::string>(v_));
    else if (isArray()) {
        const auto& a = std::get<Array>(v_);
        const bool inl = isScalarArray(a);
        out += '[';
        for (std::size_t k = 0; k < a.size(); ++k) {
            if (k) out += inl ? ", " : ",";
            if (!inl) nl(depth + 1);
            a[k].dumpTo(out, indent, depth + 1);
        }
        if (!inl && !a.empty()) nl(depth);
        out += ']';
    } else {
        const auto& o = std::get<Object>(v_);
        out += '{';
        for (std::size_t k = 0; k < o.size(); ++k) {
            if (k) out += ',';
            nl(depth + 1);
            escapeTo(out, o[k].first);
            out += indent > 0 ? ": " : ":";
            o[k].second.dumpTo(out, indent, depth + 1);
        }
        if (!o.empty()) nl(depth);
        out += '}';
    }
}

std::optional<Value> parse(std::string_view text, ParseError* err)
{
    return Parser(text).run(err);
}

} // namespace freestudio::midi::json
