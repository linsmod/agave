/* Minimal recursive JSON parser/serializer for the app_host native API.
 *
 * Unlike the legacy flat key scanner in main.cpp, this parser understands
 * nested objects/arrays and reports line/column errors. Manifest validation and
 * the broker envelope both go through it.
 */
#ifndef AGAVE_APP_JSON_H
#define AGAVE_APP_JSON_H

#include <string>
#include <utility>
#include <vector>

namespace apphost {

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object };

    Type type = Null;
    bool boolean = false;
    double number = 0;
    std::string string;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> props;

    static Json makeNull();
    static Json makeBool(bool v);
    static Json makeNumber(double v);
    static Json makeString(const std::string& v);
    static Json makeArray();
    static Json makeObject();

    bool isNull() const { return type == Null; }
    bool isBool() const { return type == Bool; }
    bool isNumber() const { return type == Number; }
    bool isString() const { return type == String; }
    bool isArray() const { return type == Array; }
    bool isObject() const { return type == Object; }

    const Json* find(const std::string& key) const;
    Json* find(const std::string& key);
    void set(const std::string& key, Json value);
    void push(Json value);

    std::string dump() const;
    void dumpTo(std::string* out) const;
};

bool parseJson(const std::string& text, Json* out, std::string* error);
std::string jsonQuote(const std::string& s);

} // namespace apphost

#endif