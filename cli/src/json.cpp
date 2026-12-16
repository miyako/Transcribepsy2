#include "json.h"

#include <cmath>
#include <cstdlib>

namespace tp2 {

bool valid_utf8(std::string_view value) {
    for (std::size_t i = 0; i < value.size();) {
        const auto first = static_cast<unsigned char>(value[i++]);
        if (first <= 0x7f) continue;
        unsigned int remaining;
        unsigned int codepoint;
        unsigned int minimum;
        if (first >= 0xc2 && first <= 0xdf) {
            remaining = 1; codepoint = first & 0x1f; minimum = 0x80;
        } else if (first >= 0xe0 && first <= 0xef) {
            remaining = 2; codepoint = first & 0x0f; minimum = 0x800;
        } else if (first >= 0xf0 && first <= 0xf4) {
            remaining = 3; codepoint = first & 0x07; minimum = 0x10000;
        } else {
            return false;
        }
        if (remaining > value.size() - i) return false;
        while (remaining-- > 0) {
            const auto next = static_cast<unsigned char>(value[i++]);
            if ((next & 0xc0) != 0x80) return false;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if (codepoint < minimum || codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff))
            return false;
    }
    return true;
}

void json_escape(std::string & out, std::string_view value) {
    static constexpr char hex[] = "0123456789abcdef";
    out += '"';
    for (unsigned char c : value) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 0x0f];
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
}

std::string json_string(std::string_view value) {
    std::string out;
    json_escape(out, value);
    return out;
}

const JsonValue * JsonValue::find(const std::string & key) const {
    if (type != Type::Object) return nullptr;
    auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
}

namespace {

class Parser {
public:
    explicit Parser(std::string_view t) : t_(t) {}

    bool run(JsonValue & out, std::string & error) {
        if (!valid_utf8(t_)) return fail(error, "invalid UTF-8");
        ws();
        if (!value(out, 0)) return fail(error, why_);
        ws();
        if (i_ != t_.size()) return fail(error, "trailing data");
        return true;
    }

private:
    bool fail(std::string & error, const std::string & what) {
        error = what + " at offset " + std::to_string(i_);
        return false;
    }
    bool bad(const char * what) {
        why_ = what;
        return false;
    }
    void ws() {
        while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\t' || t_[i_] == '\n' || t_[i_] == '\r')) ++i_;
    }
    bool literal(std::string_view word) {
        if (t_.substr(i_, word.size()) != word) return bad("invalid literal");
        i_ += word.size();
        return true;
    }
    bool value(JsonValue & v, int depth) {
        if (depth > 32) return bad("nesting too deep");
        if (i_ >= t_.size()) return bad("unexpected end");
        const char c = t_[i_];
        if (c == '{') return object(v, depth);
        if (c == '[') return array(v, depth);
        if (c == '"') {
            v.type = JsonValue::Type::String;
            return string(v.string);
        }
        if (c == 't') { v.type = JsonValue::Type::Boolean; v.boolean = true; return literal("true"); }
        if (c == 'f') { v.type = JsonValue::Type::Boolean; v.boolean = false; return literal("false"); }
        if (c == 'n') { v.type = JsonValue::Type::Null; return literal("null"); }
        return number(v);
    }
    bool object(JsonValue & v, int depth) {
        v.type = JsonValue::Type::Object;
        ++i_;
        ws();
        if (i_ < t_.size() && t_[i_] == '}') { ++i_; return true; }
        while (true) {
            ws();
            if (i_ >= t_.size() || t_[i_] != '"') return bad("expected object key");
            std::string key;
            if (!string(key)) return false;
            if (v.object.count(key)) return bad("duplicate object key");
            ws();
            if (i_ >= t_.size() || t_[i_] != ':') return bad("expected ':'");
            ++i_;
            ws();
            if (!value(v.object[key], depth + 1)) return false;
            ws();
            if (i_ < t_.size() && t_[i_] == ',') { ++i_; continue; }
            if (i_ < t_.size() && t_[i_] == '}') { ++i_; return true; }
            return bad("expected ',' or '}'");
        }
    }
    bool array(JsonValue & v, int depth) {
        v.type = JsonValue::Type::Array;
        ++i_;
        ws();
        if (i_ < t_.size() && t_[i_] == ']') { ++i_; return true; }
        while (true) {
            ws();
            v.array.emplace_back();
            if (!value(v.array.back(), depth + 1)) return false;
            ws();
            if (i_ < t_.size() && t_[i_] == ',') { ++i_; continue; }
            if (i_ < t_.size() && t_[i_] == ']') { ++i_; return true; }
            return bad("expected ',' or ']'");
        }
    }
    static int hexval(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    bool hex4(unsigned & out) {
        if (i_ + 4 > t_.size()) return bad("truncated \\u escape");
        out = 0;
        for (int k = 0; k < 4; ++k) {
            const int h = hexval(t_[i_++]);
            if (h < 0) return bad("invalid \\u escape");
            out = (out << 4) | static_cast<unsigned>(h);
        }
        return true;
    }
    static void append_utf8(std::string & s, unsigned cp) {
        if (cp < 0x80) {
            s += static_cast<char>(cp);
        } else if (cp < 0x800) {
            s += static_cast<char>(0xc0 | (cp >> 6));
            s += static_cast<char>(0x80 | (cp & 0x3f));
        } else if (cp < 0x10000) {
            s += static_cast<char>(0xe0 | (cp >> 12));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
            s += static_cast<char>(0x80 | (cp & 0x3f));
        } else {
            s += static_cast<char>(0xf0 | (cp >> 18));
            s += static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
            s += static_cast<char>(0x80 | (cp & 0x3f));
        }
    }
    bool string(std::string & s) {
        ++i_;  // opening quote
        while (true) {
            if (i_ >= t_.size()) return bad("unterminated string");
            const auto c = static_cast<unsigned char>(t_[i_]);
            if (c == '"') { ++i_; return true; }
            if (c < 0x20) return bad("control character in string");
            if (c != '\\') { s += static_cast<char>(c); ++i_; continue; }
            ++i_;
            if (i_ >= t_.size()) return bad("unterminated escape");
            const char e = t_[i_++];
            switch (e) {
                case '"': s += '"'; break;
                case '\\': s += '\\'; break;
                case '/': s += '/'; break;
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 't': s += '\t'; break;
                case 'u': {
                    unsigned cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xd800 && cp <= 0xdbff) {
                        unsigned lo;
                        if (t_.substr(i_, 2) != "\\u") return bad("lone surrogate");
                        i_ += 2;
                        if (!hex4(lo)) return false;
                        if (lo < 0xdc00 || lo > 0xdfff) return bad("lone surrogate");
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                    } else if (cp >= 0xdc00 && cp <= 0xdfff) {
                        return bad("lone surrogate");
                    }
                    append_utf8(s, cp);
                    break;
                }
                default: return bad("invalid escape");
            }
        }
    }
    bool number(JsonValue & v) {
        const std::size_t start = i_;
        if (i_ < t_.size() && t_[i_] == '-') ++i_;
        if (i_ >= t_.size()) return bad("invalid value");
        if (t_[i_] == '0') {
            ++i_;
        } else if (t_[i_] >= '1' && t_[i_] <= '9') {
            while (i_ < t_.size() && t_[i_] >= '0' && t_[i_] <= '9') ++i_;
        } else {
            return bad("invalid value");
        }
        if (i_ < t_.size() && t_[i_] == '.') {
            ++i_;
            if (i_ >= t_.size() || t_[i_] < '0' || t_[i_] > '9') return bad("invalid number");
            while (i_ < t_.size() && t_[i_] >= '0' && t_[i_] <= '9') ++i_;
        }
        if (i_ < t_.size() && (t_[i_] == 'e' || t_[i_] == 'E')) {
            ++i_;
            if (i_ < t_.size() && (t_[i_] == '+' || t_[i_] == '-')) ++i_;
            if (i_ >= t_.size() || t_[i_] < '0' || t_[i_] > '9') return bad("invalid number");
            while (i_ < t_.size() && t_[i_] >= '0' && t_[i_] <= '9') ++i_;
        }
        const std::string digits(t_.substr(start, i_ - start));
        v.type = JsonValue::Type::Number;
        v.number = std::strtod(digits.c_str(), nullptr);
        if (!std::isfinite(v.number)) return bad("number out of range");
        return true;
    }

    std::string_view t_;
    std::size_t i_ = 0;
    std::string why_ = "invalid JSON";
};

}  // namespace

bool parse_json(std::string_view text, JsonValue & out, std::string & error) {
    out = JsonValue{};
    return Parser(text).run(out, error);
}

}  // namespace tp2
