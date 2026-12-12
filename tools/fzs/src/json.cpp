// json.cpp —— JSON 序列化与严格解析
//
// 序列化：中文直接按 UTF-8 字节输出，绝不转成 \uXXXX（契约要求）。
// 解析：递归下降，只用于自检复验输出语法，不做容错（宁可直接判失败）。

#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

void AppendEscaped(std::string& out, const std::string& s) {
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
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
}

void Indent(std::string& out, int level) {
    out.push_back('\n');
    out.append(static_cast<size_t>(level) * 2, ' ');
}

void SerializeValue(const JsonValue& v, bool pretty, int level, std::string& out) {
    switch (v.kind) {
        case JsonValue::kNull:
            out += "null";
            break;
        case JsonValue::kBool:
            out += v.b ? "true" : "false";
            break;
        case JsonValue::kInt:
            out += std::to_string(v.i);
            break;
        case JsonValue::kReal: {
            // 一位小数：CPU 占用与使用率都按这个口径输出
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.1f", v.d);
            out += buf;
            break;
        }
        case JsonValue::kStr:
            AppendEscaped(out, v.s);
            break;
        case JsonValue::kArr: {
            if (v.arr.empty()) {
                out += "[]";
                break;
            }
            out.push_back('[');
            for (size_t k = 0; k < v.arr.size(); ++k) {
                if (k) out.push_back(',');
                if (pretty) Indent(out, level + 1);
                SerializeValue(v.arr[k], pretty, level + 1, out);
            }
            if (pretty) Indent(out, level);
            out.push_back(']');
            break;
        }
        case JsonValue::kObj: {
            if (v.obj.empty()) {
                out += "{}";
                break;
            }
            out.push_back('{');
            for (size_t k = 0; k < v.obj.size(); ++k) {
                if (k) out.push_back(',');
                if (pretty) Indent(out, level + 1);
                AppendEscaped(out, v.obj[k].first);
                out.push_back(':');
                if (pretty) out.push_back(' ');
                SerializeValue(v.obj[k].second, pretty, level + 1, out);
            }
            if (pretty) Indent(out, level);
            out.push_back('}');
            break;
        }
    }
}

// ---- 解析 ----

class Parser {
public:
    explicit Parser(const std::string& t) : t_(t) {}

    bool ParseDocument(JsonValue* out) {
        SkipWs();
        if (!ParseValue(out, 0)) return false;
        SkipWs();
        return pos_ == t_.size();
    }

private:
    void SkipWs() {
        while (pos_ < t_.size()) {
            char c = t_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool Literal(const char* word) {
        size_t n = std::strlen(word);
        if (t_.compare(pos_, n, word) != 0) return false;
        pos_ += n;
        return true;
    }

    bool ParseValue(JsonValue* out, int depth) {
        if (depth > 64 || pos_ >= t_.size()) return false;
        char c = t_[pos_];
        switch (c) {
            case '{': return ParseObject(out, depth);
            case '[': return ParseArray(out, depth);
            case '"': {
                std::string s;
                if (!ParseString(&s)) return false;
                *out = JsonValue::Str(std::move(s));
                return true;
            }
            case 't':
                if (!Literal("true")) return false;
                *out = JsonValue::Bool(true);
                return true;
            case 'f':
                if (!Literal("false")) return false;
                *out = JsonValue::Bool(false);
                return true;
            case 'n':
                if (!Literal("null")) return false;
                *out = JsonValue::Null();
                return true;
            default:
                return ParseNumber(out);
        }
    }

    bool ParseObject(JsonValue* out, int depth) {
        ++pos_;  // '{'
        *out = JsonValue::Object();
        SkipWs();
        if (pos_ < t_.size() && t_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            SkipWs();
            if (pos_ >= t_.size() || t_[pos_] != '"') return false;
            std::string key;
            if (!ParseString(&key)) return false;
            SkipWs();
            if (pos_ >= t_.size() || t_[pos_] != ':') return false;
            ++pos_;
            SkipWs();
            JsonValue child;
            if (!ParseValue(&child, depth + 1)) return false;
            out->obj.emplace_back(std::move(key), std::move(child));
            SkipWs();
            if (pos_ >= t_.size()) return false;
            if (t_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (t_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return false;
        }
    }

    bool ParseArray(JsonValue* out, int depth) {
        ++pos_;  // '['
        *out = JsonValue::Array();
        SkipWs();
        if (pos_ < t_.size() && t_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            SkipWs();
            JsonValue child;
            if (!ParseValue(&child, depth + 1)) return false;
            out->arr.push_back(std::move(child));
            SkipWs();
            if (pos_ >= t_.size()) return false;
            if (t_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (t_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return false;
        }
    }

    bool ParseString(std::string* out) {
        ++pos_;  // '"'
        out->clear();
        while (pos_ < t_.size()) {
            unsigned char c = static_cast<unsigned char>(t_[pos_]);
            if (c == '"') {
                ++pos_;
                return true;
            }
            if (c == '\\') {
                ++pos_;
                if (pos_ >= t_.size()) return false;
                char esc = t_[pos_++];
                switch (esc) {
                    case '"': out->push_back('"'); break;
                    case '\\': out->push_back('\\'); break;
                    case '/': out->push_back('/'); break;
                    case 'b': out->push_back('\b'); break;
                    case 'f': out->push_back('\f'); break;
                    case 'n': out->push_back('\n'); break;
                    case 'r': out->push_back('\r'); break;
                    case 't': out->push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > t_.size()) return false;
                        unsigned int cp = 0;
                        for (int k = 0; k < 4; ++k) {
                            char h = t_[pos_ + static_cast<size_t>(k)];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                            else return false;
                        }
                        pos_ += 4;
                        AppendUtf8(out, cp);
                        break;
                    }
                    default: return false;
                }
                continue;
            }
            if (c < 0x20) return false;
            out->push_back(static_cast<char>(c));
            ++pos_;
        }
        return false;
    }

    static void AppendUtf8(std::string* out, unsigned int cp) {
        if (cp < 0x80) {
            out->push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseNumber(JsonValue* out) {
        size_t start = pos_;
        bool real = false;
        if (pos_ < t_.size() && (t_[pos_] == '-' || t_[pos_] == '+')) ++pos_;
        while (pos_ < t_.size()) {
            char c = t_[pos_];
            if (c >= '0' && c <= '9') {
                ++pos_;
            } else if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
                real = true;
                ++pos_;
            } else {
                break;
            }
        }
        if (pos_ == start) return false;
        std::string num = t_.substr(start, pos_ - start);
        if (real) {
            char* end = nullptr;
            double d = std::strtod(num.c_str(), &end);
            if (!end || *end != '\0' || !std::isfinite(d)) return false;
            *out = JsonValue::Real(d);
        } else {
            char* end = nullptr;
            long long v = std::strtoll(num.c_str(), &end, 10);
            if (!end || *end != '\0') return false;
            *out = JsonValue::Int(v);
        }
        return true;
    }

    const std::string& t_;
    size_t pos_ = 0;
};

}  // namespace

std::string JsonSerialize(const JsonValue& v, bool pretty) {
    std::string out;
    out.reserve(4096);
    SerializeValue(v, pretty, 0, out);
    return out;
}

bool JsonParse(const std::string& text, JsonValue* out) {
    JsonValue tmp;
    Parser p(text);
    if (!p.ParseDocument(&tmp)) return false;
    if (out) *out = std::move(tmp);
    return true;
}
