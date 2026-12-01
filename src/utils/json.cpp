#include "wiistero/json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace wiistero {

namespace {
const Json kNull;

void appendUtf8(std::string& out, uint32_t cp) {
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

void formatNumber(double v, std::string& out) {
    if (!std::isfinite(v)) {
        out += "null"; // JSON.stringify(NaN/Infinity)
        return;
    }
    if (v == 0) {
        out += "0";
        return;
    }
    if (std::floor(v) == v && std::fabs(v) < 1e21) {
        char buf[40];
        if (std::fabs(v) < 9.2e18) {
            std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(v));
        } else {
            std::snprintf(buf, sizeof buf, "%.0f", v);
        }
        out += buf;
        return;
    }
    // Shortest representation that round-trips, in JavaScript notation.
    char buf[40];
    for (int prec = 1; prec <= 17; prec++) {
        std::snprintf(buf, sizeof buf, "%.*e", prec - 1, v);
        if (std::strtod(buf, nullptr) == v) break;
    }
    // buf is d.ddde[+-]XX; convert to JS formatting.
    std::string s = buf;
    bool neg = s[0] == '-';
    if (neg) s.erase(0, 1);
    size_t epos = s.find('e');
    std::string mant = s.substr(0, epos);
    int exp = std::atoi(s.c_str() + epos + 1);
    std::string digits;
    for (char c : mant)
        if (c != '.') digits.push_back(c);
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    int n = exp + 1; // position of decimal point relative to digits start
    int k = static_cast<int>(digits.size());
    std::string res;
    if (k <= n && n <= 21) {
        res = digits + std::string(n - k, '0');
    } else if (0 < n && n <= 21) {
        res = digits.substr(0, n) + "." + digits.substr(n);
    } else if (-6 < n && n <= 0) {
        res = "0." + std::string(-n, '0') + digits;
    } else {
        int e = n - 1;
        res = digits.substr(0, 1);
        if (k > 1) res += "." + digits.substr(1);
        res += (e < 0 ? "e-" : "e+") + std::to_string(std::abs(e));
    }
    if (neg) out.push_back('-');
    out += res;
}

struct Parser {
    std::string_view s;
    size_t i = 0;
    int maxDepth;
    std::string err;

    bool fail(const char* m) {
        if (err.empty()) err = m;
        return false;
    }
    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
    }
    bool hex4(uint32_t& out) {
        if (i + 4 > s.size()) return false;
        out = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[i + k];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= c - '0';
            else if (c >= 'a' && c <= 'f') out |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') out |= c - 'A' + 10;
            else return false;
        }
        i += 4;
        return true;
    }
    bool str(std::string& out) {
        if (i >= s.size() || s[i] != '"') return fail("expected string");
        i++;
        while (i < s.size()) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == '"') {
                i++;
                return true;
            }
            if (c < 0x20) return fail("control character in string");
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                i++;
                continue;
            }
            i++;
            if (i >= s.size()) return fail("bad escape");
            char e = s[i++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                uint32_t cp;
                if (!hex4(cp)) return fail("bad unicode escape");
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t lo;
                    if (i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        size_t save = i;
                        i += 2;
                        if (hex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        } else {
                            i = save;
                            cp = 0xFFFD;
                        }
                    } else {
                        cp = 0xFFFD;
                    }
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                appendUtf8(out, cp);
                break;
            }
            default: return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }
    bool value(Json& out, int depth) {
        if (depth > maxDepth) return fail("nesting too deep");
        ws();
        if (i >= s.size()) return fail("unexpected end");
        char c = s[i];
        if (c == '{') {
            i++;
            out = Json::object();
            ws();
            if (i < s.size() && s[i] == '}') {
                i++;
                return true;
            }
            for (;;) {
                ws();
                std::string key;
                if (!str(key)) return false;
                ws();
                if (i >= s.size() || s[i] != ':') return fail("expected ':'");
                i++;
                Json v;
                if (!value(v, depth + 1)) return false;
                out.set(std::move(key), std::move(v));
                ws();
                if (i >= s.size()) return fail("unexpected end");
                if (s[i] == ',') {
                    i++;
                    continue;
                }
                if (s[i] == '}') {
                    i++;
                    return true;
                }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            i++;
            out = Json::array();
            ws();
            if (i < s.size() && s[i] == ']') {
                i++;
                return true;
            }
            for (;;) {
                Json v;
                if (!value(v, depth + 1)) return false;
                out.push(std::move(v));
                ws();
                if (i >= s.size()) return fail("unexpected end");
                if (s[i] == ',') {
                    i++;
                    continue;
                }
                if (s[i] == ']') {
                    i++;
                    return true;
                }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            std::string v;
            if (!str(v)) return false;
            out = Json(std::move(v));
            return true;
        }
        if (s.compare(i, 4, "true") == 0) {
            i += 4;
            out = Json(true);
            return true;
        }
        if (s.compare(i, 5, "false") == 0) {
            i += 5;
            out = Json(false);
            return true;
        }
        if (s.compare(i, 4, "null") == 0) {
            i += 4;
            out = Json();
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = i;
            if (s[i] == '-') i++;
            if (i >= s.size() || !(s[i] >= '0' && s[i] <= '9')) return fail("bad number");
            if (s[i] == '0') {
                i++;
            } else {
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
            }
            if (i < s.size() && s[i] == '.') {
                i++;
                if (i >= s.size() || !(s[i] >= '0' && s[i] <= '9')) return fail("bad number");
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
            }
            if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
                i++;
                if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
                if (i >= s.size() || !(s[i] >= '0' && s[i] <= '9')) return fail("bad number");
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
            }
            std::string num(s.substr(start, i - start));
            out = Json(std::strtod(num.c_str(), nullptr));
            return true;
        }
        return fail("unexpected character");
    }
};
} // namespace

void jsonEscapeString(std::string_view s, std::string& out) {
    static const char* hex = "0123456789abcdef";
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
                out += "\\u00";
                out.push_back(hex[c >> 4]);
                out.push_back(hex[c & 15]);
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    out.push_back('"');
}

Json& Json::push(Json v) {
    if (type_ != Type::Array) {
        *this = Json::array();
    }
    items_.push_back(std::move(v));
    return items_.back();
}

const Json& Json::at(size_t i) const {
    return (isArray() && i < items_.size()) ? items_[i] : kNull;
}

const Json* Json::find(std::string_view key) const {
    if (type_ != Type::Object) return nullptr;
    for (const auto& m : members_)
        if (m.first == key) return &m.second;
    return nullptr;
}

Json* Json::find(std::string_view key) {
    if (type_ != Type::Object) return nullptr;
    for (auto& m : members_)
        if (m.first == key) return &m.second;
    return nullptr;
}

Json& Json::set(std::string key, Json v) {
    if (type_ != Type::Object) *this = Json::object();
    for (auto& m : members_) {
        if (m.first == key) {
            m.second = std::move(v);
            return m.second;
        }
    }
    members_.emplace_back(std::move(key), std::move(v));
    return members_.back().second;
}

Json& Json::operator[](std::string_view key) {
    if (type_ != Type::Object) *this = Json::object();
    if (Json* f = find(key)) return *f;
    members_.emplace_back(std::string(key), Json());
    return members_.back().second;
}

const Json& Json::get(std::string_view key) const {
    const Json* f = find(key);
    return f ? *f : kNull;
}

void Json::dump(std::string& out) const {
    switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_ ? "true" : "false"; break;
    case Type::Number: formatNumber(num_, out); break;
    case Type::String: jsonEscapeString(str_, out); break;
    case Type::Array: {
        out.push_back('[');
        bool first = true;
        for (const auto& v : items_) {
            if (!first) out.push_back(',');
            first = false;
            v.dump(out);
        }
        out.push_back(']');
        break;
    }
    case Type::Object: {
        out.push_back('{');
        bool first = true;
        for (const auto& m : members_) {
            if (!first) out.push_back(',');
            first = false;
            jsonEscapeString(m.first, out);
            out.push_back(':');
            m.second.dump(out);
        }
        out.push_back('}');
        break;
    }
    }
}

std::string Json::dump() const {
    std::string out;
    dump(out);
    return out;
}

bool Json::parse(std::string_view text, Json& out, std::string* error, int maxDepth) {
    Parser p{text, 0, maxDepth, {}};
    Json v;
    if (!p.value(v, 0)) {
        if (error) *error = p.err;
        return false;
    }
    p.ws();
    if (p.i != text.size()) {
        if (error) *error = "trailing characters";
        return false;
    }
    out = std::move(v);
    return true;
}

bool Json::operator==(const Json& o) const {
    if (type_ != o.type_) return false;
    switch (type_) {
    case Type::Null: return true;
    case Type::Bool: return bool_ == o.bool_;
    case Type::Number: return num_ == o.num_;
    case Type::String: return str_ == o.str_;
    case Type::Array: return items_ == o.items_;
    case Type::Object: return members_ == o.members_;
    }
    return false;
}

} // namespace wiistero
