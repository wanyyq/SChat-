#include "json.h"
#include <cstring>
#include <cmath>
#include <cstdio>
#include <cstdint>

namespace {

const int MAX_DEPTH = 16;
const int MAX_ITEMS = 1024;
const size_t MAX_STR = 1024 * 1024;

const char* skip_ws(const char* p, const char* end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

bool parse_string(const char*& p, const char* end, std::string& out, size_t& total) {
    if (p >= end || *p != '"') return false;
    p++;
    out.clear();
    while (p < end) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') { p++; return true; }
        if (c == '\\') {
            p++;
            if (p >= end) return false;
            char e = *p;
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    if (p + 4 >= end) return false;
                    unsigned cp = 0;
                    for (int k = 0; k < 4; k++) {
                        char h = p[1 + k];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                        else return false;
                    }
                    p += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= end && p[1] == '\\' && p[2] == 'u') {
                        unsigned lo = 0;
                        for (int k = 0; k < 4; k++) {
                            char h = p[3 + k];
                            lo <<= 4;
                            if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                            else { lo = 0; break; }
                        }
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                    }
                    if (cp < 0x80) out += (char)cp;
                    else if (cp < 0x800) {
                        out += (char)(0xC0 | (cp >> 6));
                        out += (char)(0x80 | (cp & 0x3F));
                    } else if (cp < 0x10000) {
                        out += (char)(0xE0 | (cp >> 12));
                        out += (char)(0x80 | ((cp >> 6) & 0x3F));
                        out += (char)(0x80 | (cp & 0x3F));
                    } else {
                        out += (char)(0xF0 | (cp >> 18));
                        out += (char)(0x80 | ((cp >> 12) & 0x3F));
                        out += (char)(0x80 | ((cp >> 6) & 0x3F));
                        out += (char)(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default: return false;
            }
            p++;
        } else if (c < 0x20) {
            return false;
        } else {
            out += (char)c;
            p++;
        }
        total = out.size();
        if (total > MAX_STR) return false;
    }
    return false;
}

bool parse_value(const char*& p, const char* end, Json& j, int depth);

bool parse_number(const char*& p, const char* end, Json& j) {
    const char* st = p;
    bool neg = false;
    if (p < end && *p == '-') { neg = true; p++; }
    if (p >= end) return false;
    bool isdbl = false;
    int64_t iv = 0;
    if (*p == '0') { p++; }
    else if (*p >= '1' && *p <= '9') {
        while (p < end && *p >= '0' && *p <= '9') {
            if (iv <= (INT64_MAX - 9) / 10) iv = iv * 10 + (*p - '0');
            else isdbl = true;
            p++;
        }
    } else return false;
    double dv = 0;
    if (isdbl) { dv = (double)iv; }
    if (p < end && *p == '.') {
        isdbl = true;
        dv = (double)iv;
        p++;
        double mult = 0.1;
        bool any = false;
        while (p < end && *p >= '0' && *p <= '9') { dv += (*p - '0') * mult; mult *= 0.1; any = true; p++; }
        if (!any) return false;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        isdbl = true;
        p++;
        bool eneg = false;
        if (p < end && (*p == '+' || *p == '-')) { eneg = *p == '-'; p++; }
        if (p >= end || *p < '0' || *p > '9') return false;
        double e10 = 0;
        while (p < end && *p >= '0' && *p <= '9') { e10 = e10 * 10 + (*p - '0'); if (e10 > 300) e10 = 300; p++; }
        if (eneg) e10 = -e10;
        dv = isdbl ? dv * pow(10, e10) : iv * pow(10, e10);
        isdbl = true;
    }
    (void)st;
    if (isdbl) { j.t = JType::Double; j.f = dv; }
    else { j.t = JType::Int; j.i = neg ? -iv : iv; }
    return true;
}

bool parse_value(const char*& p, const char* end, Json& j, int depth) {
    if (depth > MAX_DEPTH) return false;
    p = skip_ws(p, end);
    if (p >= end) return false;
    char c = *p;
    if (c == '{') {
        j.t = JType::Obj;
        p++;
        p = skip_ws(p, end);
        if (p < end && *p == '}') { p++; return true; }
        int cnt = 0;
        for (;;) {
            p = skip_ws(p, end);
            std::string key;
            size_t sz = 0;
            if (!parse_string(p, end, key, sz)) return false;
            p = skip_ws(p, end);
            if (p >= end || *p != ':') return false;
            p++;
            Json v;
            if (!parse_value(p, end, v, depth + 1)) return false;
            j.o.emplace_back(std::move(key), std::move(v));
            if (++cnt > MAX_ITEMS) return false;
            p = skip_ws(p, end);
            if (p >= end) return false;
            if (*p == ',') { p++; continue; }
            if (*p == '}') { p++; return true; }
            return false;
        }
    }
    if (c == '[') {
        j.t = JType::Arr;
        p++;
        p = skip_ws(p, end);
        if (p < end && *p == ']') { p++; return true; }
        int cnt = 0;
        for (;;) {
            Json v;
            if (!parse_value(p, end, v, depth + 1)) return false;
            j.a.push_back(std::move(v));
            if (++cnt > MAX_ITEMS) return false;
            p = skip_ws(p, end);
            if (p >= end) return false;
            if (*p == ',') { p++; continue; }
            if (*p == ']') { p++; return true; }
            return false;
        }
    }
    if (c == '"') {
        j.t = JType::Str;
        size_t sz = 0;
        if (!parse_string(p, end, j.s, sz)) return false;
        return true;
    }
    if (c == 't') { if (end - p >= 4 && strncmp(p, "true", 4) == 0) { p += 4; j.t = JType::Bool; j.b = true; return true; } return false; }
    if (c == 'f') { if (end - p >= 5 && strncmp(p, "false", 5) == 0) { p += 5; j.t = JType::Bool; j.b = false; return true; } return false; }
    if (c == 'n') { if (end - p >= 4 && strncmp(p, "null", 4) == 0) { p += 4; j.t = JType::Null; return true; } return false; }
    return parse_number(p, end, j);
}

} // namespace

Json json_parse(const std::string& s, bool* ok) {
    Json j;
    const char* p = s.data();
    const char* end = s.data() + s.size();
    bool r = parse_value(p, end, j, 0);
    p = skip_ws(p, end);
    if (r && p == end) {
        if (ok) *ok = true;
        return j;
    }
    if (ok) *ok = false;
    return Json();
}

static void dump_str(std::string& out, const std::string& s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    sprintf_s(b, sizeof(b), "\\u%04x", c);
                    out += b;
                } else {
                    out += (char)c;
                }
        }
    }
    out += '"';
}

static void dump(const Json& j, std::string& out) {
    switch (j.t) {
        case JType::Null: out += "null"; break;
        case JType::Bool: out += j.b ? "true" : "false"; break;
        case JType::Int: {
            char b[32];
            sprintf_s(b, sizeof(b), "%lld", (long long)j.i);
            out += b;
            break;
        }
        case JType::Double: {
            char b[40];
            sprintf_s(b, sizeof(b), "%.10g", j.f);
            out += b;
            break;
        }
        case JType::Str: dump_str(out, j.s); break;
        case JType::Arr: {
            out += '[';
            for (size_t i = 0; i < j.a.size(); i++) {
                if (i) out += ',';
                dump(j.a[i], out);
            }
            out += ']';
            break;
        }
        case JType::Obj: {
            out += '{';
            for (size_t i = 0; i < j.o.size(); i++) {
                if (i) out += ',';
                dump_str(out, j.o[i].first);
                out += ':';
                dump(j.o[i].second, out);
            }
            out += '}';
            break;
        }
    }
}

std::string json_dump(const Json& j) {
    std::string out;
    dump(j, out);
    return out;
}
