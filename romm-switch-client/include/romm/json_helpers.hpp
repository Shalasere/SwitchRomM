#pragma once
#include "mini/json.hpp"
#include <cstdio>
#include <string>

namespace romm {
inline std::string jsonQuote(const std::string& value) {
    std::string out = "\"";
    for (unsigned char ch : value) {
        if (ch == '"' || ch == '\\') {
            out += '\\';
            out += static_cast<char>(ch);
        } else if (ch < 0x20) {
            char buf[7];
            std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
            out += buf;
        } else {
            out += static_cast<char>(ch);
        }
    }
    return out + '"';
}

inline std::string jsonString(const mini::Object& obj, const std::string& key) {
    auto it = obj.find(key);
    return it != obj.end() && it->second.type == mini::Value::Type::String ? it->second.str : std::string();
}
} // namespace romm
