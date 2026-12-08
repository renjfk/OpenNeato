#include "json_fields.h"

// Append s to out, escaped for embedding in a JSON string (", \\, newlines, control chars).
static void appendEscaped(String& out, const char *s) {
    for (; *s; s++) {
        char c = *s;
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += c;
                }
                break;
        }
    }
}

// -- JsonObject --------------------------------------------------------------

void JsonObject::key(const char *k) {
    if (body.length() > 0)
        body += ',';
    body += '"';
    body += k;
    body += "\":";
}

JsonObject& JsonObject::str(const char *k, const char *value) {
    key(k);
    body += '"';
    appendEscaped(body, value);
    body += '"';
    return *this;
}

JsonObject& JsonObject::str(const char *k, const String& value) {
    return str(k, value.c_str());
}

JsonObject& JsonObject::flag(const char *k, bool value) {
    key(k);
    body += value ? "true" : "false";
    return *this;
}

JsonObject& JsonObject::real(const char *k, float value, unsigned int decimals) {
    key(k);
    body += String(value, decimals);
    return *this;
}

JsonObject& JsonObject::raw(const char *k, const String& json) {
    key(k);
    body += json;
    return *this;
}

JsonObject& JsonObject::merge(const JsonObject& other) {
    if (other.body.length() == 0)
        return *this;
    if (body.length() > 0)
        body += ',';
    body += other.body;
    return *this;
}

void JsonObject::appendDigits(unsigned long long value) {
    char buf[24];
    char *p = buf + sizeof(buf);
    *--p = '\0';
    do {
        *--p = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value > 0);
    body += p;
}

JsonObject& JsonObject::unsignedNum(const char *k, unsigned long long value) {
    key(k);
    appendDigits(value);
    return *this;
}

JsonObject& JsonObject::signedNum(const char *k, long long value) {
    key(k);
    if (value < 0) {
        body += '-';
        // Negate in unsigned space so LLONG_MIN does not overflow
        appendDigits(0ULL - static_cast<unsigned long long>(value));
    } else {
        appendDigits(static_cast<unsigned long long>(value));
    }
    return *this;
}

String JsonObject::toString() const {
    String out;
    out.reserve(body.length() + 2);
    out += '{';
    out += body;
    out += '}';
    return out;
}

// -- JSON parsing (inverse of serialization) ---------------------------------

// Skip whitespace characters (space, tab, CR, LF)
static int skipWs(const String& s, int pos) {
    int len = static_cast<int>(s.length());
    while (pos < len) {
        char c = s.charAt(pos);
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            break;
        pos++;
    }
    return pos;
}

// Parse a JSON string value starting at pos (which must point to the opening quote).
// Returns the position after the closing quote, or -1 on error.
// The unescaped string content is written to `out`.
static int parseString(const String& s, int pos, String& out) {
    int len = static_cast<int>(s.length());
    if (pos >= len || s.charAt(pos) != '"')
        return -1;
    pos++; // skip opening quote

    out = "";
    while (pos < len) {
        char c = s.charAt(pos);
        if (c == '\\' && pos + 1 < len) {
            pos++;
            char esc = s.charAt(pos);
            switch (esc) {
                case '"':
                    out += '"';
                    break;
                case '\\':
                    out += '\\';
                    break;
                case 'n':
                    out += '\n';
                    break;
                case 'r':
                    out += '\r';
                    break;
                case 't':
                    out += '\t';
                    break;
                default:
                    out += esc;
                    break;
            }
            pos++;
            continue;
        }
        if (c == '"')
            return pos + 1; // past closing quote
        out += c;
        pos++;
    }
    return -1; // unterminated string
}

// Parse a JSON literal value (number, bool, null) starting at pos.
// Returns the position after the value, or -1 on error.
// The raw text is written to `out`, type is inferred.
static int parseLiteral(const String& s, int pos, String& out, FieldType& type) {
    int len = static_cast<int>(s.length());
    if (pos >= len)
        return -1;

    // Check for true/false
    if (s.substring(pos, pos + 4) == "true") {
        out = "true";
        type = FIELD_BOOL;
        return pos + 4;
    }
    if (s.substring(pos, pos + 5) == "false") {
        out = "false";
        type = FIELD_BOOL;
        return pos + 5;
    }

    // Check for null — store as empty string
    if (s.substring(pos, pos + 4) == "null") {
        out = "";
        type = FIELD_STRING;
        return pos + 4;
    }

    // Number: consume digits, dot, minus, e/E, +
    int start = pos;
    bool hasDot = false;
    while (pos < len) {
        char c = s.charAt(pos);
        if (c == '.')
            hasDot = true;
        if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E') {
            pos++;
            continue;
        }
        break;
    }
    if (pos == start)
        return -1; // not a valid literal

    out = s.substring(start, pos);
    type = hasDot ? FIELD_FLOAT : FIELD_INT;
    return pos;
}

std::vector<Field> fieldsFromJson(const String& json) {
    std::vector<Field> fields;
    int len = static_cast<int>(json.length());
    int pos = skipWs(json, 0);

    // Expect opening brace
    if (pos >= len || json.charAt(pos) != '{')
        return fields;
    pos++;

    while (true) {
        pos = skipWs(json, pos);
        if (pos >= len)
            break;

        // End of object
        if (json.charAt(pos) == '}')
            break;

        // Comma between entries
        if (json.charAt(pos) == ',') {
            pos++;
            continue;
        }

        // Parse key
        String key;
        pos = parseString(json, pos, key);
        if (pos < 0)
            return fields; // parse error

        // Expect colon
        pos = skipWs(json, pos);
        if (pos >= len || json.charAt(pos) != ':')
            return fields;
        pos++;
        pos = skipWs(json, pos);

        // Parse value
        if (pos >= len)
            return fields;

        String value;
        FieldType type;
        if (json.charAt(pos) == '"') {
            // String value
            pos = parseString(json, pos, value);
            if (pos < 0)
                return fields;
            type = FIELD_STRING;
        } else {
            // Literal value (number, bool, null)
            pos = parseLiteral(json, pos, value, type);
            if (pos < 0)
                return fields;
        }

        fields.push_back({key, value, type});
    }

    return fields;
}

const Field *findField(const std::vector<Field>& fields, const char *key) {
    for (size_t i = 0; i < fields.size(); i++) {
        if (fields[i].key == key)
            return &fields[i];
    }
    return nullptr;
}

String JsonSerializable::toJson() const {
    JsonObject obj;
    writeFields(obj);
    return obj.toString();
}

bool JsonSerializable::fromJson(const String& json) {
    std::vector<Field> fields = fieldsFromJson(json);
    if (fields.empty())
        return false;
    return fromFields(fields);
}
