#pragma once
// Small JSON reader used for config files and RomM/GitHub API responses (part of SwitchRomM,
// GPL-3.0). It is lenient rather than validating: numbers are read as 64-bit integers, and
// nesting deeper than kMaxDepth is rejected.

#include <string>
#include <unordered_map>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>

namespace mini {

struct Value;
using Object = std::unordered_map<std::string, Value>;
using Array = std::vector<Value>;

struct Value {
    enum class Type { String, Number, Bool, Null, Object, Array } type{Type::Null};
    std::string str;
    int64_t number{0};
    bool boolean{false};
    Object object;
    Array array;
};

inline void skip_ws(const std::string& s, size_t& i) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
        i++;
    }
}

inline void append_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

inline bool parse_hex4(const std::string& s, size_t& i, uint32_t& out) {
    if (i + 4 > s.size()) {
        return false;
    }
    out = 0;
    for (size_t k = 0; k < 4; ++k) {
        const char c = s[i++];
        out <<= 4;
        if (c >= '0' && c <= '9') {
            out |= static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            out |= static_cast<uint32_t>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            out |= static_cast<uint32_t>(c - 'A' + 10);
        } else {
            return false;
        }
    }
    return true;
}

// Decodes all RFC 8259 escapes, including \uXXXX and UTF-16 surrogate pairs (to UTF-8).
inline bool parse_string(const std::string& s, size_t& i, std::string& out) {
    if (s[i] != '"') {
        return false;
    }
    i++;
    out.clear();
    while (i < s.size()) {
        char c = s[i++];
        if (c == '"') {
            return true;
        }
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (i >= s.size()) {
            return false;
        }
        const char esc = s[i++];
        switch (esc) {
            case '"':
            case '\\':
            case '/':
                out.push_back(esc);
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                uint32_t cp = 0;
                if (!parse_hex4(s, i, cp)) {
                    return false;
                }
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    // High surrogate: combine with the following \uDC00-\uDFFF low surrogate.
                    uint32_t low = 0;
                    if (i + 2 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        size_t j = i + 2;
                        if (parse_hex4(s, j, low) && low >= 0xDC00 && low <= 0xDFFF) {
                            i = j;
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                        } else {
                            cp = 0xFFFD;
                        }
                    } else {
                        cp = 0xFFFD;
                    }
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = 0xFFFD; // unpaired low surrogate
                }
                append_utf8(out, cp);
                break;
            }
            default:
                return false; // invalid escape
        }
    }
    return false;
}

// Objects and arrays nest by recursion, so deep input would overflow the (small) thread stack.
// No real RomM, GitHub or config document comes close to this depth.
constexpr int kMaxDepth = 64;

inline bool parse_object(const std::string& s, size_t& i, Object& out, int depth = 0); // fwd
inline bool parse_array(const std::string& s, size_t& i, Array& out, int depth = 0);

inline bool parse_value(const std::string& s, size_t& i, Value& out, int depth = 0) {
    skip_ws(s, i);
    if (i >= s.size()) {
        return false;
    }
    if (s[i] == '"') {
        out.type = Value::Type::String;
        return parse_string(s, i, out.str);
    }
    if (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '-') {
        size_t start = i;
        while (i < s.size()) {
            char c = s[i];
            if (std::isdigit(static_cast<unsigned char>(c)) || c == '-' || c == '+' || c == '.' || c == 'e' ||
                c == 'E') {
                i++;
            } else {
                break;
            }
        }
        out.type = Value::Type::Number;
        const std::string token = s.substr(start, i - start);
        if (token.find_first_of("eE") != std::string::npos) {
            // "1e3" is 1000, not the 1 that integer parsing would stop at. Clamp to the int64 range.
            const double d = std::strtod(token.c_str(), nullptr);
            out.number = d >= 9.2e18 ? INT64_MAX : (d <= -9.2e18 ? INT64_MIN : static_cast<int64_t>(d));
        } else {
            out.number = std::strtoll(token.c_str(), nullptr, 10);
        }
        return true;
    }
    if (s.compare(i, 4, "true") == 0) {
        out.type = Value::Type::Bool;
        out.boolean = true;
        i += 4;
        return true;
    }
    if (s.compare(i, 5, "false") == 0) {
        out.type = Value::Type::Bool;
        out.boolean = false;
        i += 5;
        return true;
    }
    if (s.compare(i, 4, "null") == 0) {
        out.type = Value::Type::Null;
        i += 4;
        return true;
    }
    if (s[i] == '{') {
        out.type = Value::Type::Object;
        return parse_object(s, i, out.object, depth + 1);
    }
    if (s[i] == '[') {
        out.type = Value::Type::Array;
        return parse_array(s, i, out.array, depth + 1);
    }
    return false;
}

inline bool parse_object(const std::string& s, size_t& i, Object& out, int depth) {
    skip_ws(s, i);
    if (depth > kMaxDepth || i >= s.size() || s[i] != '{') {
        return false;
    }
    i++;
    skip_ws(s, i);
    while (i < s.size() && s[i] != '}') {
        std::string key;
        if (!parse_string(s, i, key)) {
            return false;
        }
        skip_ws(s, i);
        if (i >= s.size() || s[i] != ':') {
            return false;
        }
        i++;
        Value v;
        if (!parse_value(s, i, v, depth)) {
            return false;
        }
        out[key] = std::move(v);
        skip_ws(s, i);
        if (i < s.size() && s[i] == ',') {
            i++;
            skip_ws(s, i);
        }
    }
    if (i < s.size() && s[i] == '}') {
        i++;
        return true;
    }
    return false;
}

inline bool parse_array(const std::string& s, size_t& i, Array& out, int depth) {
    skip_ws(s, i);
    if (depth > kMaxDepth || i >= s.size() || s[i] != '[') {
        return false;
    }
    i++;
    skip_ws(s, i);
    while (i < s.size() && s[i] != ']') {
        Value v;
        if (!parse_value(s, i, v, depth)) {
            return false;
        }
        out.push_back(std::move(v));
        skip_ws(s, i);
        if (i < s.size() && s[i] == ',') {
            i++;
            skip_ws(s, i);
        }
    }
    if (i < s.size() && s[i] == ']') {
        i++;
        return true;
    }
    return false;
}

inline bool parse(const std::string& s, Object& out) {
    size_t i = 0;
    return parse_object(s, i, out);
}

inline bool parse(const std::string& s, Array& out) {
    size_t i = 0;
    return parse_array(s, i, out);
}

} // namespace mini
