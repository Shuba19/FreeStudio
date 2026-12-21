#pragma once
// Tiny tolerant JSON reader, enough for VST3 moduleinfo.json (which is JSON5-flavoured:
// trailing commas and // comments occur). Internal to the plugins module; the project
// switches to nlohmann/json in milestone 4 and this file goes away.

#include <cctype>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace freestudio::plugins::json {

struct Value {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Value> arr;
    std::map<std::string, Value> obj;

    const Value* get(const std::string& key) const
    {
        if (type != Object)
            return nullptr;
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
    std::string getString(const std::string& key) const
    {
        const Value* v = get(key);
        return v && v->type == String ? v->str : std::string{};
    }
};

class Parser {
public:
    explicit Parser(std::string_view s) : s_(s) {}

    bool parse(Value& out)
    {
        if (!value(out, 0))
            return false;
        ws();
        return i_ == s_.size();
    }

private:
    void ws()
    {
        while (i_ < s_.size()) {
            if (std::isspace(static_cast<unsigned char>(s_[i_]))) {
                ++i_;
            } else if (s_.substr(i_, 2) == "//") {
                while (i_ < s_.size() && s_[i_] != '\n')
                    ++i_;
            } else if (s_.substr(i_, 2) == "/*") {
                auto end = s_.find("*/", i_ + 2);
                i_ = end == std::string_view::npos ? s_.size() : end + 2;
            } else {
                break;
            }
        }
    }

    bool value(Value& v, int depth)
    {
        if (depth > 64)
            return false;
        ws();
        if (i_ >= s_.size())
            return false;
        const char c = s_[i_];
        if (c == '{') return object(v, depth);
        if (c == '[') return array(v, depth);
        if (c == '"') { v.type = Value::String; return string(v.str); }
        if (s_.substr(i_, 4) == "true") { v.type = Value::Bool; v.b = true; i_ += 4; return true; }
        if (s_.substr(i_, 5) == "false") { v.type = Value::Bool; i_ += 5; return true; }
        if (s_.substr(i_, 4) == "null") { i_ += 4; return true; }
        return number(v);
    }

    bool object(Value& v, int depth)
    {
        v.type = Value::Object;
        ++i_;
        while (true) {
            ws();
            if (i_ < s_.size() && s_[i_] == '}') { ++i_; return true; }
            std::string key;
            if (i_ >= s_.size() || s_[i_] != '"' || !string(key))
                return false;
            ws();
            if (i_ >= s_.size() || s_[i_] != ':')
                return false;
            ++i_;
            Value child;
            if (!value(child, depth + 1))
                return false;
            v.obj[key] = std::move(child);
            ws();
            if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
            if (i_ < s_.size() && s_[i_] == '}') { ++i_; return true; }
            return false;
        }
    }

    bool array(Value& v, int depth)
    {
        v.type = Value::Array;
        ++i_;
        while (true) {
            ws();
            if (i_ < s_.size() && s_[i_] == ']') { ++i_; return true; }
            Value child;
            if (!value(child, depth + 1))
                return false;
            v.arr.push_back(std::move(child));
            ws();
            if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
            if (i_ < s_.size() && s_[i_] == ']') { ++i_; return true; }
            return false;
        }
    }

    bool string(std::string& out)
    {
        ++i_;  // opening quote
        while (i_ < s_.size()) {
            char c = s_[i_++];
            if (c == '"')
                return true;
            if (c == '\\' && i_ < s_.size()) {
                char e = s_[i_++];
                switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u':
                    // Keep it simple: non-ASCII escapes become '?'. Names are display-only.
                    i_ = std::min(i_ + 4, s_.size());
                    out += '?';
                    break;
                default: out += e;
                }
            } else {
                out += c;
            }
        }
        return false;
    }

    bool number(Value& v)
    {
        const auto start = i_;
        while (i_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[i_])) || s_[i_] == '-' ||
                                  s_[i_] == '+' || s_[i_] == '.' || s_[i_] == 'e' || s_[i_] == 'E'))
            ++i_;
        if (start == i_)
            return false;
        v.type = Value::Number;
        try {
            v.num = std::stod(std::string(s_.substr(start, i_ - start)));
        } catch (...) {
            return false;
        }
        return true;
    }

    std::string_view s_;
    std::size_t i_ = 0;
};

} // namespace freestudio::plugins::json
