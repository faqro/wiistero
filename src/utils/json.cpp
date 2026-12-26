#include "wiistero/json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>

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

// 10^0 .. 10^15, all exact as doubles
constexpr double kPow10[] = {1e0, 1e1, 1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                             1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};

// Appends m / 10^frac ("-12.05"), without printf: it is slow, above all on consoles without an FPU.
void appendDecimal(std::string& out, bool negative, uint64_t m, int frac) {
    char buf[32];
    char* const end = buf + sizeof buf;
    char* p = end;
    int digits = 0;
    do {
        // most values fit in 32 bits, where division is far cheaper on 32-bit CPUs
        if (m <= UINT32_MAX) {
            uint32_t s = static_cast<uint32_t>(m);
            *--p = static_cast<char>('0' + s % 10);
            m = s / 10;
        } else {
            *--p = static_cast<char>('0' + m % 10);
            m /= 10;
        }
        if (++digits == frac) *--p = '.';
    } while (m != 0 || digits < frac + 1);
    if (negative) *--p = '-';
    out.append(p, static_cast<size_t>(end - p));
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
    const double a = std::fabs(v);
    if (a < 9e15 && std::floor(v) == v) {
        appendDecimal(out, v < 0, static_cast<uint64_t>(a), 0);
        return;
    }
    if (std::floor(v) == v && a < 1e21) {
        char buf[40];
        if (a < 9.2e18) {
            std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(v));
        } else {
            std::snprintf(buf, sizeof buf, "%.0f", v);
        }
        out += buf;
        return;
    }
    // Fast path for values with a few decimals (the fewest that round-trip is JavaScript's shortest form).
    if (a >= 1e-4 && a < 1e9) {
        for (int frac = 1; frac <= 6; frac++) {
            const double m = std::floor(a * kPow10[frac] + 0.5);
            if (m / kPow10[frac] == a) {
                appendDecimal(out, v < 0, static_cast<uint64_t>(m), frac);
                return;
            }
        }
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
} // namespace

struct JsonParser {
    std::string_view s;
    size_t i = 0;
    int maxDepth;
    std::string err;
    // Children of the objects and arrays being parsed: each finished one moves its own into a vector of exactly that
    // size, so parsed values neither regrow while parsing nor keep spare capacity.
    std::vector<Json::Member> members;
    std::vector<Json> items;

    template <class T>
    static void moveTail(std::vector<T>& scratch, size_t first, std::vector<T>& out) {
        const auto from = scratch.begin() + static_cast<std::ptrdiff_t>(first);
        out.assign(std::make_move_iterator(from), std::make_move_iterator(scratch.end()));
        scratch.erase(from, scratch.end());
    }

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
            // copy the run up to the next quote, escape or control character in one go
            size_t run = i;
            while (run < s.size()) {
                const unsigned char c = static_cast<unsigned char>(s[run]);
                if (c == '"' || c == '\\' || c < 0x20) break;
                run++;
            }
            if (run > i) {
                out.append(s.data() + i, run - i);
                i = run;
                continue;
            }
            const char c = s[i];
            if (c == '"') {
                i++;
                return true;
            }
            if (c != '\\') return fail("control character in string");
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
    // `out` must be freshly constructed (null); it is filled in place.
    bool value(Json& out, int depth) {
        if (depth > maxDepth) return fail("nesting too deep");
        ws();
        if (i >= s.size()) return fail("unexpected end");
        char c = s[i];
        if (c == '{') {
            i++;
            out.type_ = Json::Type::Object;
            ws();
            if (i < s.size() && s[i] == '}') {
                i++;
                return true;
            }
            const size_t first = members.size(); // of this object, on the scratch stack
            members.reserve(16);
            for (;;) {
                ws();
                std::string key;
                if (!str(key)) return false;
                ws();
                if (i >= s.size() || s[i] != ':') return fail("expected ':'");
                i++;
                Json v;
                if (!value(v, depth + 1)) return false;
                size_t at = first;
                while (at < members.size() && members[at].first != key) at++;
                if (at < members.size()) {
                    members[at].second = std::move(v); // duplicate key: the last one wins, as in JSON.parse
                } else {
                    members.emplace_back(std::move(key), std::move(v));
                }
                ws();
                if (i >= s.size()) return fail("unexpected end");
                if (s[i] == ',') {
                    i++;
                    continue;
                }
                if (s[i] == '}') {
                    i++;
                    moveTail(members, first, out.members_);
                    return true;
                }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            i++;
            out.type_ = Json::Type::Array;
            ws();
            if (i < s.size() && s[i] == ']') {
                i++;
                return true;
            }
            const size_t first = items.size();
            items.reserve(16);
            for (;;) {
                Json v;
                if (!value(v, depth + 1)) return false;
                items.push_back(std::move(v));
                ws();
                if (i >= s.size()) return fail("unexpected end");
                if (s[i] == ',') {
                    i++;
                    continue;
                }
                if (s[i] == ']') {
                    i++;
                    moveTail(items, first, out.items_);
                    return true;
                }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            out.type_ = Json::Type::String;
            return str(out.str_);
        }
        if (s.compare(i, 4, "true") == 0) {
            i += 4;
            out.type_ = Json::Type::Bool;
            out.bool_ = true;
            return true;
        }
        if (s.compare(i, 5, "false") == 0) {
            i += 5;
            out.type_ = Json::Type::Bool;
            return true;
        }
        if (s.compare(i, 4, "null") == 0) {
            i += 4;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) return number(out);
        return fail("unexpected character");
    }
    bool digit() const { return i < s.size() && s[i] >= '0' && s[i] <= '9'; }
    bool number(Json& out) {
        const size_t start = i;
        const bool negative = s[i] == '-';
        if (negative) i++;
        if (!digit()) return fail("bad number");
        // Up to 15 significant digits are exact in a double, so m / 10^frac is correctly rounded: no strtod needed
        uint64_t m = 0;
        int digits = 0, frac = 0;
        auto take = [&] {
            if (digits < 16) m = m * 10 + static_cast<unsigned>(s[i] - '0');
            if (m != 0) digits++;
            i++;
        };
        if (s[i] == '0') {
            i++;
        } else {
            while (digit()) take();
        }
        if (i < s.size() && s[i] == '.') {
            i++;
            if (!digit()) return fail("bad number");
            while (digit()) {
                take();
                frac++;
            }
        }
        bool exact = digits <= 15 && frac <= 15;
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            exact = false;
            i++;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
            if (!digit()) return fail("bad number");
            while (digit()) i++;
        }
        if (exact) {
            double v = m <= INT32_MAX ? static_cast<double>(static_cast<int32_t>(m)) : static_cast<double>(m);
            if (frac) v /= kPow10[frac];
            out = Json(negative ? -v : v);
        } else {
            const std::string num(s.substr(start, i - start));
            out = Json(std::strtod(num.c_str(), nullptr));
        }
        return true;
    }
};

void jsonEscapeString(std::string_view s, std::string& out) {
    static const char* hex = "0123456789abcdef";
    out.push_back('"');
    size_t done = 0; // s[0, done) has been appended
    for (size_t i = 0; i < s.size(); i++) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0x20 && c != '"' && c != '\\') continue;
        out.append(s.data() + done, i - done);
        done = i + 1;
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            out += "\\u00";
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    out.append(s.data() + done, s.size() - done);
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
    JsonParser p{text, 0, maxDepth, {}, {}, {}};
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
