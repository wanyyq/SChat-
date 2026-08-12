#include "util.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <sys/stat.h>

std::string tolower_ascii(const std::string& s) {
    std::string r = s;
    for (size_t i = 0; i < r.size(); i++) {
        char c = r[i];
        if (c >= 'A' && c <= 'Z') r[i] = c + 32;
    }
    return r;
}

bool utf8_valid(const std::string& s) {
    size_t i = 0, n = s.size();
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { i++; continue; }
        int extra;
        if ((c & 0xE0) == 0xC0) extra = 1;
        else if ((c & 0xF0) == 0xE0) extra = 2;
        else if ((c & 0xF8) == 0xF0) extra = 3;
        else return false;
        if (i + extra >= n) return false;
        if (extra == 1 && (c & 0x1E) == 0) return false;
        for (int k = 1; k <= extra; k++) {
            unsigned char cc = (unsigned char)s[i + k];
            if ((cc & 0xC0) != 0x80) return false;
        }
        if (extra == 2) {
            unsigned char c1 = (unsigned char)s[i + 1];
            if (c == 0xE0 && c1 < 0xA0) return false;
            if (c == 0xED && c1 > 0x9F) return false;
        }
        if (extra == 3) {
            unsigned char c1 = (unsigned char)s[i + 1];
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c == 0xF4 && c1 > 0x8F) return false;
            if (c > 0xF4) return false;
        }
        i += 1 + extra;
    }
    return true;
}

// Remove ASCII control chars only. Multi-byte UTF-8 continuation bytes (0x80-0xBF)
// must never be touched; invalid UTF-8 is rejected later by utf8_valid().
std::string strip_controls(const std::string& s) {
    std::string r;
    r.reserve(s.size());
    for (unsigned char c : s) {
        if (c == '\n') { r += '\n'; continue; }
        if (c == '\t') { r += ' '; continue; }
        if (c < 0x20 || c == 0x7F) continue;
        r += (char)c;
    }
    return r;
}

std::string strip_all_controls(const std::string& s) {
    std::string r;
    r.reserve(s.size());
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F) continue;
        r += (char)c;
    }
    return r;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b-1] == ' ' || s[b-1] == '\t' || s[b-1] == '\r' || s[b-1] == '\n')) b--;
    return s.substr(a, b - a);
}

bool hex_valid(const std::string& s) {
    if (s.empty() || s.size() % 2 != 0) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

void rand_bytes(unsigned char* buf, size_t n) {
    NTSTATUS st = BCryptGenRandom(NULL, buf, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (st != 0) { /* fallback: low entropy */ for (size_t i = 0; i < n; i++) buf[i] = (unsigned char)(GetTickCount() + i * 7919); }
}

std::string rand_hex(int nbytes) {
    std::vector<unsigned char> b((size_t)nbytes);
    rand_bytes(b.data(), b.size());
    static const char* h = "0123456789abcdef";
    std::string r;
    r.reserve(nbytes * 2);
    for (unsigned char c : b) { r += h[c >> 4]; r += h[c & 15]; }
    return r;
}

std::string rand_alnum(int len) {
    static const char* a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    std::vector<unsigned char> b((size_t)len);
    rand_bytes(b.data(), b.size());
    std::string r;
    for (unsigned char c : b) r += a[c % 62];
    return r;
}

std::string base64_encode(const unsigned char* d, size_t n) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string r;
    r.reserve(((n + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= n) {
        unsigned v = (d[i] << 16) | (d[i+1] << 8) | d[i+2];
        r += tbl[(v >> 18) & 63]; r += tbl[(v >> 12) & 63];
        r += tbl[(v >> 6) & 63]; r += tbl[v & 63];
        i += 3;
    }
    if (i + 1 == n) {
        unsigned v = d[i] << 16;
        r += tbl[(v >> 18) & 63]; r += tbl[(v >> 12) & 63]; r += "==";
    } else if (i + 2 == n) {
        unsigned v = (d[i] << 16) | (d[i+1] << 8);
        r += tbl[(v >> 18) & 63]; r += tbl[(v >> 12) & 63]; r += tbl[(v >> 6) & 63]; r += '=';
    }
    return r;
}

bool sha1(const unsigned char* d, size_t n, unsigned char out[20]) {
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hh = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, NULL, 0) != 0) return false;
    if (BCryptCreateHash(alg, &hh, NULL, 0, NULL, 0, 0) != 0) { BCryptCloseAlgorithmProvider(alg, 0); return false; }
    BCryptHashData(hh, (PUCHAR)d, (ULONG)n, 0);
    BCryptFinishHash(hh, out, 20, 0);
    BCryptDestroyHash(hh);
    BCryptCloseAlgorithmProvider(alg, 0);
    return true;
}

int64_t now_ms() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((((int64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) - 116444736000000000LL) / 10000;
}

int64_t now_s() { return (int64_t)time(NULL); }

std::string date_str(time_t t) {
    struct tm tmv;
    localtime_s(&tmv, &t);
    char b[32];
    sprintf_s(b, sizeof(b), "%04d-%02d-%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
    return b;
}

std::string datetime_str(time_t t) {
    struct tm tmv;
    localtime_s(&tmv, &t);
    char b[40];
    sprintf_s(b, sizeof(b), "%04d-%02d-%02d %02d:%02d:%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
              tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    return b;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string url_decode(const std::string& s) {
    std::string r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hexval(s[i+1]), lo = hexval(s[i+2]);
            if (hi >= 0 && lo >= 0) { r += (char)((hi << 4) | lo); i += 2; continue; }
        }
        if (s[i] == '+') { r += ' '; continue; }
        r += s[i];
    }
    return r;
}

std::string url_encode(const std::string& s) {
    static const char* h = "0123456789ABCDEF";
    std::string r;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            r += (char)c;
        } else {
            r += '%'; r += h[c >> 4]; r += h[c & 15];
        }
    }
    return r;
}

std::string lower_ext(const std::string& fname) {
    size_t p = fname.find_last_of('.');
    if (p == std::string::npos || p + 1 >= fname.size()) return "";
    std::string e = fname.substr(p + 1);
    return tolower_ascii(e);
}

bool ext_in_list(const std::string& fname, const std::vector<std::string>& exts) {
    std::string e = lower_ext(fname);
    if (e.empty()) return false;
    for (const auto& x : exts) if (x == e) return true;
    return false;
}

std::string sanitize_header_filename(const std::string& s) {
    std::string r;
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F || c == '"' || c == '\\' || c == '\'' || c == ';' || c == '/' || c == '<' || c == '>' || c == '*' || c == '|' || c == '?' || c == ':') continue;
        r += (char)c;
    }
    r = trim(r);
    if (r.empty()) r = "file";
    return r;
}

std::string fmt_size(uint64_t n) {
    char b[64];
    if (n < 1024) { sprintf_s(b, sizeof(b), "%llu B", (unsigned long long)n); return b; }
    if (n < 1024 * 1024) { sprintf_s(b, sizeof(b), "%.1f KB", n / 1024.0); return b; }
    if (n < 1024ULL * 1024 * 1024) { sprintf_s(b, sizeof(b), "%.1f MB", n / (1024.0 * 1024)); return b; }
    sprintf_s(b, sizeof(b), "%.1f GB", n / (1024.0 * 1024 * 1024));
    return b;
}

bool file_exists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFREG);
}

bool read_file_all(const std::string& p, std::vector<unsigned char>& out) {
    FILE* f = NULL;
    if (fopen_s(&f, p.c_str(), "rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return false; }
    out.resize((size_t)sz);
    size_t rd = sz > 0 ? fread(out.data(), 1, (size_t)sz, f) : 0;
    fclose(f);
    return rd == (size_t)sz;
}

bool write_file_all(const std::string& p, const void* d, size_t n) {
    FILE* f = NULL;
    if (fopen_s(&f, p.c_str(), "wb") != 0 || !f) return false;
    size_t wr = n > 0 ? fwrite(d, 1, n, f) : 0;
    fclose(f);
    return wr == n;
}

bool mkdirs(const std::string& p) {
    std::string cur;
    size_t i = 0;
    if (p.size() >= 2 && p[1] == ':') { cur = p.substr(0, 2); i = 3; }
    else if (!p.empty() && (p[0] == '/' || p[0] == '\\')) { cur = p.substr(0, 1); i = 1; }
    while (i <= p.size()) {
        size_t j = p.find_first_of("/\\", i);
        std::string part = (j == std::string::npos) ? p : p.substr(0, j);
        if (!part.empty()) {
            if (!CreateDirectoryA(part.c_str(), NULL)) {
                DWORD e = GetLastError();
                if (e != ERROR_ALREADY_EXISTS) {
                    struct stat st;
                    if (stat(part.c_str(), &st) != 0 || !(st.st_mode & S_IFDIR)) return false;
                }
            }
        }
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return true;
}

std::string content_type_for_ext(const std::string& ext) {
    std::string e = tolower_ascii(ext);
    if (e == "png") return "image/png";
    if (e == "jpg" || e == "jpeg") return "image/jpeg";
    if (e == "webp") return "image/webp";
    if (e == "gif") return "image/gif";
    if (e == "ico") return "image/x-icon";
    if (e == "html" || e == "htm") return "text/html; charset=utf-8";
    if (e == "css") return "text/css; charset=utf-8";
    if (e == "js" || e == "mjs") return "text/javascript; charset=utf-8";
    if (e == "json") return "application/json; charset=utf-8";
    if (e == "woff") return "font/woff";
    if (e == "woff2") return "font/woff2";
    if (e == "svg") return "image/svg+xml";
    if (e == "pdf") return "application/pdf";
    if (e == "txt" || e == "md") return "text/plain; charset=utf-8";
    if (e == "mp4") return "video/mp4";
    if (e == "webm") return "video/webm";
    if (e == "mp3") return "audio/mpeg";
    if (e == "wav") return "audio/wav";
    if (e == "ogg") return "audio/ogg";
    return "application/octet-stream";
}

int64_t parse_id(const std::string& s) {
    if (s.empty() || s.size() > 18) return -1;
    int64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return -1;
        v = v * 10 + (c - '0');
        if (v < 0) return -1;
    }
    return v;
}
