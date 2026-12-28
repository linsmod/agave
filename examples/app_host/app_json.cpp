#include "app_json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace apphost {

Json Json::makeNull() { return Json(); }
Json Json::makeBool(bool v) { Json j; j.type = Bool; j.boolean = v; return j; }
Json Json::makeNumber(double v) { Json j; j.type = Number; j.number = v; return j; }
Json Json::makeString(const std::string& v) { Json j; j.type = String; j.string = v; return j; }
Json Json::makeArray() { Json j; j.type = Array; return j; }
Json Json::makeObject() { Json j; j.type = Object; return j; }

const Json* Json::find(const std::string& key) const
{
    for (size_t i = 0; i < props.size(); ++i) {
        if (props[i].first == key)
            return &props[i].second;
    }
    return NULL;
}

Json* Json::find(const std::string& key)
{
    for (size_t i = 0; i < props.size(); ++i) {
        if (props[i].first == key)
            return &props[i].second;
    }
    return NULL;
}

void Json::set(const std::string& key, Json value)
{
    if (type != Object)
        type = Object;
    for (size_t i = 0; i < props.size(); ++i) {
        if (props[i].first == key) {
            props[i].second = value;
            return;
        }
    }
    props.push_back(std::make_pair(key, value));
}

void Json::push(Json value)
{
    if (type != Array)
        type = Array;
    items.push_back(value);
}

static void appendEscapedUtf8(std::string* out, unsigned cp)
{
    if (cp <= 0x7F) {
        out->push_back((char)cp);
    } else if (cp <= 0x7FF) {
        out->push_back((char)(0xC0 | (cp >> 6)));
        out->push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out->push_back((char)(0xE0 | (cp >> 12)));
        out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out->push_back((char)(0xF0 | (cp >> 18)));
        out->push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back((char)(0x80 | (cp & 0x3F)));
    }
}

std::string jsonQuote(const std::string& s)
{
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');

    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];

        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                out += buf;
            } else {
                out.push_back((char)c);
            }
            break;
        }
    }

    out.push_back('"');
    return out;
}

void Json::dumpTo(std::string* out) const
{
    char buf[64];

    switch (type) {
    case Null:
        *out += "null";
        break;
    case Bool:
        *out += boolean ? "true" : "false";
        break;
    case Number: {
        if (!std::isfinite(number)) {
            *out += "null";
        } else if (number == (double)(long long)number &&
                   number >= -9007199254740992.0 && number <= 9007199254740992.0) {
            snprintf(buf, sizeof(buf), "%lld", (long long)number);
            *out += buf;
        } else {
            snprintf(buf, sizeof(buf), "%.17g", number);
            *out += buf;
        }
        break;
    }
    case String:
        *out += jsonQuote(string);
        break;
    case Array:
        out->push_back('[');
        for (size_t i = 0; i < items.size(); ++i) {
            if (i)
                out->push_back(',');
            items[i].dumpTo(out);
        }
        out->push_back(']');
        break;
    case Object:
        out->push_back('{');
        for (size_t i = 0; i < props.size(); ++i) {
            if (i)
                out->push_back(',');
            *out += jsonQuote(props[i].first);
            out->push_back(':');
            props[i].second.dumpTo(out);
        }
        out->push_back('}');
        break;
    }
}

std::string Json::dump() const
{
    std::string out;
    dumpTo(&out);
    return out;
}

namespace {

class Parser {
public:
    Parser(const std::string& text) : text_(text), pos_(0), line_(1), col_(1) {}

    bool parse(Json* out, std::string* error)
    {
        skipWs();
        if (!parseValue(out, 0)) {
            if (error)
                *error = error_;
            return false;
        }
        skipWs();
        if (pos_ != text_.size()) {
            fail("unexpected trailing characters");
            if (error)
                *error = error_;
            return false;
        }
        return true;
    }

private:
    const std::string& text_;
    size_t pos_;
    int line_;
    int col_;
    std::string error_;

    char peek() const { return pos_ < text_.size() ? text_[pos_] : '\0'; }
    bool eof() const { return pos_ >= text_.size(); }

    char take()
    {
        if (eof())
            return '\0';
        char c = text_[pos_++];
        if (c == '\n') {
            ++line_;
            col_ = 1;
        } else {
            ++col_;
        }
        return c;
    }

    void fail(const std::string& msg)
    {
        if (error_.empty()) {
            char buf[32];
            snprintf(buf, sizeof(buf), "line %d, column %d: ", line_, col_);
            error_ = std::string(buf) + msg;
        }
    }

    void skipWs()
    {
        for (;;) {
            char c = peek();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                take();
            else
                break;
        }
    }

    bool parseValue(Json* out, int depth)
    {
        if (depth > 128) {
            fail("nesting too deep");
            return false;
        }
        skipWs();
        char c = peek();

        if (c == '{')
            return parseObject(out, depth);
        if (c == '[')
            return parseArray(out, depth);
        if (c == '"') {
            std::string s;
            if (!parseString(&s))
                return false;
            *out = Json::makeString(s);
            return true;
        }
        if (c == 't') {
            if (text_.compare(pos_, 4, "true") != 0) {
                fail("invalid literal");
                return false;
            }
            pos_ += 4; col_ += 4;
            *out = Json::makeBool(true);
            return true;
        }
        if (c == 'f') {
            if (text_.compare(pos_, 5, "false") != 0) {
                fail("invalid literal");
                return false;
            }
            pos_ += 5; col_ += 5;
            *out = Json::makeBool(false);
            return true;
        }
        if (c == 'n') {
            if (text_.compare(pos_, 4, "null") != 0) {
                fail("invalid literal");
                return false;
            }
            pos_ += 4; col_ += 4;
            *out = Json::makeNull();
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9'))
            return parseNumber(out);

        fail("expected value");
        return false;
    }

    bool parseObject(Json* out, int depth)
    {
        take(); /* { */
        *out = Json::makeObject();
        skipWs();
        if (peek() == '}') {
            take();
            return true;
        }
        for (;;) {
            skipWs();
            if (peek() != '"') {
                fail("expected object key string");
                return false;
            }
            std::string key;
            if (!parseString(&key))
                return false;
            skipWs();
            if (take() != ':') {
                fail("expected ':' after object key");
                return false;
            }
            Json value;
            if (!parseValue(&value, depth + 1))
                return false;
            out->set(key, value);
            skipWs();
            char c = take();
            if (c == '}')
                return true;
            if (c != ',') {
                fail("expected ',' or '}' in object");
                return false;
            }
        }
    }

    bool parseArray(Json* out, int depth)
    {
        take(); /* [ */
        *out = Json::makeArray();
        skipWs();
        if (peek() == ']') {
            take();
            return true;
        }
        for (;;) {
            Json value;
            if (!parseValue(&value, depth + 1))
                return false;
            out->push(value);
            skipWs();
            char c = take();
            if (c == ']')
                return true;
            if (c != ',') {
                fail("expected ',' or ']' in array");
                return false;
            }
        }
    }

    static int hexVal(char c)
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    bool parseHex4(unsigned* out)
    {
        if (pos_ + 4 > text_.size()) {
            fail("truncated \\u escape");
            return false;
        }
        unsigned cp = 0;
        for (int i = 0; i < 4; ++i) {
            int d = hexVal(text_[pos_ + i]);
            if (d < 0) {
                fail("invalid \\u escape");
                return false;
            }
            cp = (cp << 4) | (unsigned)d;
        }
        pos_ += 4;
        col_ += 4;
        *out = cp;
        return true;
    }

    bool parseString(std::string* out)
    {
        if (take() != '"') {
            fail("expected string");
            return false;
        }
        std::string s;
        for (;;) {
            if (eof()) {
                fail("unterminated string");
                return false;
            }
            unsigned char c = (unsigned char)take();
            if (c == '"') {
                *out = s;
                return true;
            }
            if (c < 0x20) {
                fail("unescaped control character in string");
                return false;
            }
            if (c != '\\') {
                s.push_back((char)c);
                continue;
            }
            if (eof()) {
                fail("unterminated escape");
                return false;
            }
            char e = take();
            switch (e) {
            case '"': s.push_back('"'); break;
            case '\\': s.push_back('\\'); break;
            case '/': s.push_back('/'); break;
            case 'b': s.push_back('\b'); break;
            case 'f': s.push_back('\f'); break;
            case 'n': s.push_back('\n'); break;
            case 'r': s.push_back('\r'); break;
            case 't': s.push_back('\t'); break;
            case 'u': {
                unsigned cp = 0;
                if (!parseHex4(&cp))
                    return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos_ + 6 <= text_.size() && text_[pos_] == '\\' &&
                        text_[pos_ + 1] == 'u') {
                        pos_ += 2;
                        col_ += 2;
                        unsigned lo = 0;
                        if (!parseHex4(&lo))
                            return false;
                        if (lo >= 0xDC00 && lo <= 0xDFFF)
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else {
                            fail("invalid low surrogate");
                            return false;
                        }
                    } else {
                        fail("missing low surrogate");
                        return false;
                    }
                }
                appendEscapedUtf8(&s, cp);
                break;
            }
            default:
                fail("invalid escape character");
                return false;
            }
        }
    }

    bool parseNumber(Json* out)
    {
        size_t start = pos_;
        if (peek() == '-')
            take();
        if (peek() == '0') {
            take();
        } else if (peek() >= '1' && peek() <= '9') {
            while (peek() >= '0' && peek() <= '9')
                take();
        } else {
            fail("invalid number");
            return false;
        }
        if (peek() == '.') {
            take();
            if (!(peek() >= '0' && peek() <= '9')) {
                fail("expected digit after decimal point");
                return false;
            }
            while (peek() >= '0' && peek() <= '9')
                take();
        }
        if (peek() == 'e' || peek() == 'E') {
            take();
            if (peek() == '+' || peek() == '-')
                take();
            if (!(peek() >= '0' && peek() <= '9')) {
                fail("expected exponent digits");
                return false;
            }
            while (peek() >= '0' && peek() <= '9')
                take();
        }
        std::string token = text_.substr(start, pos_ - start);
        char* end = NULL;
        double v = strtod(token.c_str(), &end);
        if (!end || *end != '\0') {
            fail("invalid number");
            return false;
        }
        *out = Json::makeNumber(v);
        return true;
    }
};

} // namespace

bool parseJson(const std::string& text, Json* out, std::string* error)
{
    Parser p(text);
    return p.parse(out, error);
}

} // namespace apphost