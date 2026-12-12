#pragma once

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace flab {

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object };
    Type type = Null;
    bool bval = false;
    double nval = 0.0;
    std::string sval;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj; // preserves insertion order

    Json() = default;
    Json(std::nullptr_t) : type(Null) {}
    Json(bool b) : type(Bool), bval(b) {}
    Json(int n) : type(Number), nval(static_cast<double>(n)) {}
    Json(int64_t n) : type(Number), nval(static_cast<double>(n)) {}
    Json(size_t n) : type(Number), nval(static_cast<double>(n)) {}
    Json(double n) : type(Number), nval(n) {}
    Json(const char* s) : type(String), sval(s ? s : "") {}
    Json(std::string s) : type(String), sval(std::move(s)) {}

    static Json array() { Json j; j.type = Array; return j; }
    static Json object() { Json j; j.type = Object; return j; }

    bool isNull() const { return type == Null; }
    bool isBool() const { return type == Bool; }
    bool isNumber() const { return type == Number; }
    bool isString() const { return type == String; }
    bool isArray() const { return type == Array; }
    bool isObject() const { return type == Object; }

    const Json* find(const std::string& key) const {
        if (type != Object) return nullptr;
        for (const auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    Json* findMut(const std::string& key) {
        if (type != Object) return nullptr;
        for (auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    Json& operator[](const std::string& key) {
        if (type == Null) type = Object;
        if (type != Object) throw std::runtime_error("Json is not an object");
        for (auto& kv : obj) {
            if (kv.first == key) return kv.second;
        }
        obj.emplace_back(key, Json());
        return obj.back().second;
    }

    const Json& at(const std::string& key) const {
        const Json* p = find(key);
        if (!p) throw std::runtime_error("Missing key: " + key);
        return *p;
    }

    void push(Json v) {
        if (type == Null) type = Array;
        if (type != Array) throw std::runtime_error("Json is not an array");
        arr.push_back(std::move(v));
    }

    double asDouble(double def = 0.0) const { return type == Number ? nval : def; }
    int asInt(int def = 0) const { return type == Number ? static_cast<int>(std::llround(nval)) : def; }
    bool isInteger() const { return type == Number && std::isfinite(nval) && std::floor(nval) == nval; }
    std::string asString(const std::string& def = "") const { return type == String ? sval : def; }
    bool asBool(bool def = false) const { return type == Bool ? bval : def; }

    static void escapeString(std::string& out, const std::string& s) {
        out.push_back('"');
        for (unsigned char c : s) {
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
                        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        out += buf;
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
            }
        }
        out.push_back('"');
    }

    void dumpTo(std::string& out) const {
        switch (type) {
            case Null: out += "null"; break;
            case Bool: out += (bval ? "true" : "false"); break;
            case Number: {
                if (!std::isfinite(nval)) {
                    out += "null";
                } else if (nval == 0.0) {
                    out += "0";
                } else {
                    char buf[64];
                    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), nval);
                    if (ec == std::errc()) {
                        out.append(buf, ptr);
                    } else {
                        std::ostringstream oss;
                        oss << std::setprecision(15) << nval;
                        out += oss.str();
                    }
                }
                break;
            }
            case String:
                escapeString(out, sval);
                break;
            case Array:
                out.push_back('[');
                for (size_t i = 0; i < arr.size(); ++i) {
                    if (i) out.push_back(',');
                    arr[i].dumpTo(out);
                }
                out.push_back(']');
                break;
            case Object:
                out.push_back('{');
                for (size_t i = 0; i < obj.size(); ++i) {
                    if (i) out.push_back(',');
                    escapeString(out, obj[i].first);
                    out.push_back(':');
                    obj[i].second.dumpTo(out);
                }
                out.push_back('}');
                break;
        }
    }

    std::string dump() const {
        std::string out;
        out.reserve(256);
        dumpTo(out);
        return out;
    }

    static Json parse(const std::string& src) {
        size_t pos = 0;
        if (src.size() >= 3 &&
            static_cast<unsigned char>(src[0]) == 0xEF &&
            static_cast<unsigned char>(src[1]) == 0xBB &&
            static_cast<unsigned char>(src[2]) == 0xBF) {
            pos = 3;
        }
        auto skip = [&]() {
            while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\n' || src[pos] == '\r' || src[pos] == '\t')) {
                ++pos;
            }
        };
        auto parseStr = [&]() -> std::string {
            skip();
            if (pos >= src.size() || src[pos] != '"') throw std::runtime_error("Expected string");
            ++pos;
            std::string out;
            while (pos < src.size() && src[pos] != '"') {
                unsigned char c = static_cast<unsigned char>(src[pos++]);
                if (c == '\\') {
                    if (pos >= src.size()) throw std::runtime_error("Unterminated escape");
                    char esc = src[pos++];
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
                            if (pos + 4 > src.size()) throw std::runtime_error("Invalid unicode escape");
                            uint32_t cp = 0;
                            for (int k = 0; k < 4; ++k) {
                                char h = src[pos++];
                                cp <<= 4;
                                if (h >= '0' && h <= '9') cp |= (h - '0');
                                else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                                else throw std::runtime_error("Invalid hex in unicode escape");
                            }
                            if (cp < 0x80) {
                                out.push_back(static_cast<char>(cp));
                            } else if (cp < 0x800) {
                                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                            } else {
                                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                            }
                            break;
                        }
                        default: out.push_back(esc); break;
                    }
                } else {
                    out.push_back(static_cast<char>(c));
                }
            }
            if (pos >= src.size() || src[pos] != '"') throw std::runtime_error("Unterminated string");
            ++pos;
            return out;
        };

        auto parseVal = [&](auto& self) -> Json {
            skip();
            if (pos >= src.size()) throw std::runtime_error("Unexpected end of JSON");
            char c = src[pos];
            if (c == '"') {
                return Json(parseStr());
            }
            if (c == '{') {
                ++pos;
                Json o = Json::object();
                skip();
                if (pos < src.size() && src[pos] == '}') { ++pos; return o; }
                while (true) {
                    std::string k = parseStr();
                    skip();
                    if (pos >= src.size() || src[pos] != ':') throw std::runtime_error("Expected ':'");
                    ++pos;
                    Json v = self(self);
                    o[k] = std::move(v);
                    skip();
                    if (pos < src.size() && src[pos] == ',') { ++pos; continue; }
                    if (pos < src.size() && src[pos] == '}') { ++pos; break; }
                    throw std::runtime_error("Expected ',' or '}'");
                }
                return o;
            }
            if (c == '[') {
                ++pos;
                Json a = Json::array();
                skip();
                if (pos < src.size() && src[pos] == ']') { ++pos; return a; }
                while (true) {
                    a.push(self(self));
                    skip();
                    if (pos < src.size() && src[pos] == ',') { ++pos; continue; }
                    if (pos < src.size() && src[pos] == ']') { ++pos; break; }
                    throw std::runtime_error("Expected ',' or ']'");
                }
                return a;
            }
            if (c == 't' && src.compare(pos, 4, "true") == 0) { pos += 4; return Json(true); }
            if (c == 'f' && src.compare(pos, 5, "false") == 0) { pos += 5; return Json(false); }
            if (c == 'n' && src.compare(pos, 4, "null") == 0) { pos += 4; return Json(nullptr); }
            if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
                size_t start = pos;
                if (src[pos] == '-') ++pos;
                while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
                if (pos < src.size() && src[pos] == '.') {
                    ++pos;
                    if (pos >= src.size() || !std::isdigit(static_cast<unsigned char>(src[pos])))
                        throw std::runtime_error("Invalid number");
                    while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
                }
                if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
                    ++pos;
                    if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
                    if (pos >= src.size() || !std::isdigit(static_cast<unsigned char>(src[pos])))
                        throw std::runtime_error("Invalid exponent");
                    while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
                }
                double val = 0.0;
                auto [ptr, ec] = std::from_chars(src.data() + start, src.data() + pos, val);
                if (ec != std::errc() || ptr != src.data() + pos) {
                    val = std::stod(src.substr(start, pos - start));
                }
                return Json(val);
            }
            throw std::runtime_error("Unexpected character in JSON");
        };

        Json res = parseVal(parseVal);
        skip();
        if (pos != src.size()) throw std::runtime_error("Trailing data in JSON");
        return res;
    }
};

} // namespace flab
