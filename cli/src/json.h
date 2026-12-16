// Minimal strict JSON support for the CLI protocol.
//
// Output: json_escape() produces RFC 8259 strings from UTF-8 input.
// Input:  parse_json() parses one complete JSON text (used for stdin control
//         lines). It rejects invalid UTF-8, trailing data, duplicate keys,
//         lone surrogates and nesting deeper than 32 levels.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace tp2 {

bool valid_utf8(std::string_view value);
void json_escape(std::string & out, std::string_view value);
std::string json_string(std::string_view value);

struct JsonValue {
    enum class Type { Null, Boolean, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<JsonValue> array;
    std::map<std::string, JsonValue> object;

    const JsonValue * find(const std::string & key) const;
};

// Returns false and sets `error` (with a byte offset) on any violation.
bool parse_json(std::string_view text, JsonValue & out, std::string & error);

}  // namespace tp2
