#ifndef JSON_FIELDS_H
#define JSON_FIELDS_H

#include <Arduino.h>
#include <type_traits>
#include <vector>

// Lightweight JSON serialization and parsing.
//
// Serialization: JsonObject appends members straight into a single String, so
// keys stay as flash literals and no per-field temporaries are allocated.
// Parsing: fieldsFromJson() turns a flat JSON object into a list of Fields.

// Builder for the members of a flat JSON object.
//   JsonObject().str("ssid", ssid).num("rssi", rssi).flag("ok", true).toString()
//   -> {"ssid":"...","rssi":-60,"ok":true}
class JsonObject {
public:
    JsonObject& str(const char *key, const String& value);
    JsonObject& str(const char *key, const char *value);
    JsonObject& flag(const char *key, bool value);
    JsonObject& real(const char *key, float value, unsigned int decimals = 2);
    // Pre-serialized JSON value (object, array, number) inserted verbatim.
    JsonObject& raw(const char *key, const String& json);
    // Append all members of another object.
    JsonObject& merge(const JsonObject& other);

    // Integers of any width; bool and floating point have their own methods.
    template<typename T, typename = typename std::enable_if<std::is_integral<T>::value>::type>
    JsonObject& num(const char *key, T value) {
        static_assert(!std::is_same<T, bool>::value, "use flag() for bool");
        if (std::is_signed<T>::value)
            return signedNum(key, static_cast<long long>(value));
        return unsignedNum(key, static_cast<unsigned long long>(value));
    }

    // Members without the surrounding braces, for embedding in a larger object.
    const String& members() const { return body; }
    // Complete object including braces.
    String toString() const;

private:
    String body;

    void key(const char *k);
    void appendDigits(unsigned long long value);
    JsonObject& signedNum(const char *key, long long value);
    JsonObject& unsignedNum(const char *key, unsigned long long value);
};

// -- Parsing -----------------------------------------------------------------

enum FieldType { FIELD_INT, FIELD_FLOAT, FIELD_BOOL, FIELD_STRING };

struct Field {
    String key;
    String value;
    FieldType type;
};

// Parse a flat JSON object string into a list of fields.
// Values are stored as raw strings; type is inferred from JSON syntax:
//   "..." -> FIELD_STRING, true/false -> FIELD_BOOL, contains '.' -> FIELD_FLOAT, else FIELD_INT
// Returns empty vector on parse error.
std::vector<Field> fieldsFromJson(const String& json);

// Look up a field by key. Returns nullptr if not found.
const Field *findField(const std::vector<Field>& fields, const char *key);

// Base struct for JSON-serializable types.
// Flat types implement writeFields(); types with nested data override toJson().
struct JsonSerializable {
    virtual ~JsonSerializable() = default;
    virtual void writeFields(JsonObject& obj) const {}
    virtual String toJson() const;

    // Populate struct members from parsed fields. Subclasses should only update
    // members for which a matching field exists (partial update support).
    // Returns true if at least one field was applied.
    virtual bool fromFields(const std::vector<Field>& fields) { return false; }

    // Convenience: parse JSON and apply fields in one step.
    bool fromJson(const String& json);
};

#endif // JSON_FIELDS_H
