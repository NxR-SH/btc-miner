#include "btcminer/json.hpp"

#include <cstdlib>

namespace btcminer::json {

namespace {
const Value& null_value() {
    static const Value v;
    return v;
}
const Value::Array& empty_array() {
    static const Value::Array a;
    return a;
}
const Value::Object& empty_object() {
    static const Value::Object o;
    return o;
}
const std::string& empty_string() {
    static const std::string s;
    return s;
}

struct Parser {
    const std::string& text;
    size_t pos = 0;
    bool ok = true;

    explicit Parser(const std::string& t) : text(t) {}

    void skip_ws() {
        while (pos < text.size()) {
            char c = text[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos;
            } else {
                break;
            }
        }
    }

    bool eof() const { return pos >= text.size(); }
    char peek() const { return text[pos]; }

    void fail() { ok = false; }

    bool expect(char c) {
        skip_ws();
        if (eof() || text[pos] != c) {
            fail();
            return false;
        }
        ++pos;
        return true;
    }

    bool parse_value(Value& out) {
        skip_ws();
        if (eof()) {
            fail();
            return false;
        }
        char c = peek();
        switch (c) {
            case '{': return parse_object(out);
            case '[': return parse_array(out);
            case '"': {
                std::string s;
                if (!parse_string(s)) return false;
                out = Value(std::move(s));
                return true;
            }
            case 't':
                if (text.compare(pos, 4, "true") == 0) {
                    pos += 4;
                    out = Value(true);
                    return true;
                }
                fail();
                return false;
            case 'f':
                if (text.compare(pos, 5, "false") == 0) {
                    pos += 5;
                    out = Value(false);
                    return true;
                }
                fail();
                return false;
            case 'n':
                if (text.compare(pos, 4, "null") == 0) {
                    pos += 4;
                    out = Value();
                    return true;
                }
                fail();
                return false;
            default: return parse_number(out);
        }
    }

    bool parse_number(Value& out) {
        size_t start = pos;
        if (!eof() && (text[pos] == '-' || text[pos] == '+')) ++pos;
        bool any = false;
        while (!eof() && ((text[pos] >= '0' && text[pos] <= '9') || text[pos] == '.' ||
                          text[pos] == 'e' || text[pos] == 'E' || text[pos] == '-' ||
                          text[pos] == '+')) {
            ++pos;
            any = true;
        }
        if (!any) {
            fail();
            return false;
        }
        out = Value(std::strtod(text.substr(start, pos - start).c_str(), nullptr));
        return true;
    }

    bool parse_string(std::string& out) {
        if (!expect('"')) return false;
        out.clear();
        while (!eof()) {
            char c = text[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (eof()) break;
                char esc = text[pos++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        // Basic \uXXXX handling (BMP only).
                        if (pos + 4 > text.size()) {
                            fail();
                            return false;
                        }
                        unsigned code = static_cast<unsigned>(
                            std::strtoul(text.substr(pos, 4).c_str(), nullptr, 16));
                        pos += 4;
                        if (code < 0x80) {
                            out.push_back(static_cast<char>(code));
                        } else if (code < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default:
                        fail();
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        fail();
        return false;
    }

    bool parse_array(Value& out) {
        if (!expect('[')) return false;
        Value::Array arr;
        skip_ws();
        if (!eof() && peek() == ']') {
            ++pos;
            out = Value(std::move(arr));
            return true;
        }
        while (true) {
            Value item;
            if (!parse_value(item)) return false;
            arr.push_back(std::move(item));
            skip_ws();
            if (eof()) {
                fail();
                return false;
            }
            if (text[pos] == ',') {
                ++pos;
                continue;
            }
            if (text[pos] == ']') {
                ++pos;
                out = Value(std::move(arr));
                return true;
            }
            fail();
            return false;
        }
    }

    bool parse_object(Value& out) {
        if (!expect('{')) return false;
        Value::Object obj;
        skip_ws();
        if (!eof() && peek() == '}') {
            ++pos;
            out = Value(std::move(obj));
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key)) return false;
            if (!expect(':')) return false;
            Value item;
            if (!parse_value(item)) return false;
            obj.emplace(std::move(key), std::move(item));
            skip_ws();
            if (eof()) {
                fail();
                return false;
            }
            if (text[pos] == ',') {
                ++pos;
                continue;
            }
            if (text[pos] == '}') {
                ++pos;
                out = Value(std::move(obj));
                return true;
            }
            fail();
            return false;
        }
    }
};
}  // namespace

Value::Value(bool b) : type_(Type::Bool), bool_(b) {}
Value::Value(double n) : type_(Type::Number), number_(n) {}
Value::Value(std::string s) : type_(Type::String), string_(std::move(s)) {}
Value::Value(Array a) : type_(Type::Array), array_(std::move(a)) {}
Value::Value(Object o) : type_(Type::Object), object_(std::move(o)) {}

bool Value::as_bool(bool fallback) const {
    return type_ == Type::Bool ? bool_ : fallback;
}

double Value::as_number(double fallback) const {
    return type_ == Type::Number ? number_ : fallback;
}

int64_t Value::as_int(int64_t fallback) const {
    return type_ == Type::Number ? static_cast<int64_t>(number_) : fallback;
}

const std::string& Value::as_string() const {
    return type_ == Type::String ? string_ : empty_string();
}

const Value::Array& Value::as_array() const {
    return type_ == Type::Array ? array_ : empty_array();
}

const Value::Object& Value::as_object() const {
    return type_ == Type::Object ? object_ : empty_object();
}

const Value& Value::operator[](const std::string& key) const {
    if (type_ != Type::Object) return null_value();
    auto it = object_.find(key);
    return it == object_.end() ? null_value() : it->second;
}

bool Value::has(const std::string& key) const {
    return type_ == Type::Object && object_.count(key) > 0;
}

Value parse(const std::string& text, bool* ok) {
    Parser p(text);
    Value result;
    bool success = p.parse_value(result) && [&] {
        p.skip_ws();
        return p.eof();
    }();
    if (ok) *ok = success;
    return success ? result : Value();
}

}  // namespace btcminer::json
