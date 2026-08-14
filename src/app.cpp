#include "app.h"
#include "util.h"
#include "json.h"
#include "net.h"
#include "db.h"
#include "res.h"

#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <map>

// ---------------------------------------------------------------------------
// Global state
// ---------------------------------------------------------------------------

static std::string g_dataDir;
static std::string g_serverName;
static int g_port = 8080;
static std::string g_adminPass = "admins";
static SOCKET g_listener = INVALID_SOCKET; // closed by the console thread to trigger a restart
static const char* kVersion = "1.1.0";

struct Session;
static CRITICAL_SECTION g_lock; // guards maps
static std::map<std::string, Session*> g_sessions; // token -> session
static std::map<std::string, Session*> g_byNick;   // lower(nick) -> online session

struct Session {
    volatile LONG refs = 1;
    std::string token, nick;
    bool admin = false;
    CRITICAL_SECTION lock; // guards ws pointer / wsAlive / uploads / msgTimes
    NetConn* ws = NULL;
    SOCKET sock = INVALID_SOCKET;
    bool wsAlive = false;
    int64_t lastSeen = 0;
    int uploads = 0;
    std::vector<int64_t> msgTimes;
    void grab() { InterlockedIncrement(&refs); }
    void drop() { if (InterlockedDecrement(&refs) == 0) delete this; }
};

static const std::vector<std::string> kImageExts = { "png", "jpg", "jpeg", "webp", "gif", "ico" };
static const std::vector<std::string> kFileExts = {
    "zip", "7z", "rar", "tar", "gz",
    "exe", "msi", "apk",
    "doc", "docx", "xls", "xlsx", "ppt", "pptx", "pdf", "txt", "md", "csv", "json", "xml", "epub", "rtf", "odt", "ods", "odp",
    "mp4", "avi", "mkv", "mov", "wmv", "flv", "webm", "m4v", "ts", "3gp",
    "mp3", "wav", "flac", "m4a", "aac", "ogg", "opus", "wma"
};

static const int64_t kMaxImage = 10LL * 1024 * 1024;
static const int64_t kMaxFile = 512LL * 1024 * 1024;
static const int kImageKeepDays = 7;
static const int kFileKeepDays = 5;

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

static bool load_config(std::string& err) {
    std::string path = g_dataDir + "\\setting.json";
    if (!file_exists(path)) {
        Json j = Json::obj();
        j.put("name", Json::str(g_serverName));
        j.put("port", Json::integer(g_port));
        std::string s = json_dump(j);
        write_file_all(path, s.data(), s.size());
    }
    std::vector<unsigned char> raw;
    if (!read_file_all(path, raw)) { err = "cannot read setting.json"; return false; }
    std::string s((const char*)raw.data(), raw.size());
    bool ok = false;
    Json j = json_parse(s, &ok);
    if (!ok || !j.is_obj()) { err = "setting.json is not valid JSON"; return false; }
    const Json* name = j.get("name");
    if (name && name->is_str()) {
        std::string n = trim(strip_all_controls(name->str_val()));
        if (!n.empty() && n.size() <= 60) g_serverName = n;
    }
    const Json* port = j.get("port");
    if (port && port->is_int()) {
        int64_t p = port->int_val();
        if (p >= 1 && p <= 65535) g_port = (int)p;
    }
    return true;
}

static void load_env() {
    std::string path = g_dataDir + "\\.env";
    std::string content;
    if (!file_exists(path)) {
        content = "PASSWORD=\"" + g_adminPass + "\"\r\n";
        write_file_all(path, content.data(), content.size());
    } else {
        std::vector<unsigned char> raw;
        if (read_file_all(path, raw)) content.assign((const char*)raw.data(), raw.size());
    }
    size_t p = content.find("PASSWORD=");
    if (p != std::string::npos) {
        p += 9;
        size_t e = content.find_first_of("\r\n", p);
        std::string v = trim(content.substr(p, e == std::string::npos ? std::string::npos : e - p));
        while (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
        if (!v.empty()) g_adminPass = v;
    }
}

// ---------------------------------------------------------------------------
// HTTP primitives
// ---------------------------------------------------------------------------

struct HttpReq {
    std::string method, path, query;
    std::map<std::string, std::string> headers; // lowercased names
    int64_t contentLength = -1;
    bool keepAlive = true;
};

static bool ieq(const std::string& a, const char* b) {
    if (a.size() != strlen(b)) return false;
    for (size_t i = 0; i < a.size(); i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
    }
    return true;
}

static const char* reason_phrase(int status) {
    switch (status) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 409: return "Conflict";
        case 411: return "Length Required";
        case 413: return "Payload Too Large";
        case 429: return "Too Many Requests";
        case 500: return "Internal Server Error";
        default: return "Error";
    }
}

static void response(NetConn* c, int status, const std::string& ctype, const void* body, size_t bodyLen,
                     bool noStore, const std::string& extraHeaders = "") {
    std::string head = "HTTP/1.1 " + std::to_string(status) + " " + reason_phrase(status) + "\r\n";
    head += "Content-Type: " + ctype + "\r\n";
    head += "Content-Length: " + std::to_string(bodyLen) + "\r\n";
    head += "Connection: keep-alive\r\n";
    head += "Access-Control-Allow-Origin: *\r\n";
    head += "X-Content-Type-Options: nosniff\r\n";
    head += "Referrer-Policy: no-referrer\r\n";
    head += "X-Frame-Options: SAMEORIGIN\r\n";
    head += "Cache-Control: " + std::string(noStore ? "no-store" : "private, max-age=300") + "\r\n";
    head += "Content-Security-Policy: default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; "
            "img-src 'self' data:; font-src 'self'; connect-src 'self' ws: wss:; frame-ancestors 'self'; base-uri 'self'; "
            "form-action 'self'; object-src 'none'\r\n";
    head += extraHeaders;
    head += "\r\n";
    std::vector<char> out;
    out.reserve(head.size() + bodyLen);
    out.insert(out.end(), head.begin(), head.end());
    out.insert(out.end(), (const char*)body, (const char*)body + bodyLen);
    net_write(c, out.data(), (int)out.size());
}

static void response_status(NetConn* c, int status) {
    response(c, status, "text/plain; charset=utf-8", "", 0, true);
}

static void response_json(NetConn* c, int status, const Json& j) {
    std::string s = json_dump(j);
    response(c, status, "application/json; charset=utf-8", s.data(), s.size(), true);
}

static Json err_json(const std::string& msg) {
    Json j = Json::obj();
    j.put("ok", Json::boolean(false));
    j.put("err", Json::str(msg));
    return j;
}

static Json ok_json() {
    Json j = Json::obj();
    j.put("ok", Json::boolean(true));
    return j;
}

static bool read_exact(NetConn* c, char* buf, int len) {
    int off = 0;
    while (off < len) {
        int n = net_read(c, buf + off, len - off);
        if (n <= 0) return false;
        off += n;
    }
    return true;
}

// Buffered request reader: keeps extra bytes (body data that arrived with the head) in pending.
static bool read_request_head(NetConn* c, std::string& head, std::string& pending) {
    head.clear();
    for (;;) {
        size_t p = pending.find("\r\n\r\n");
        if (p != std::string::npos) {
            head = pending.substr(0, p + 4);
            pending.erase(0, p + 4);
            return true;
        }
        if (pending.size() > 16384) return false;
        char tmp[4096];
        int n = net_read(c, tmp, sizeof(tmp));
        if (n <= 0) return false;
        pending.append(tmp, (size_t)n);
    }
}

// Read exactly len body bytes, consuming from pending first.
static bool read_body(NetConn* c, std::string& pending, std::string& body, int64_t len) {
    body.clear();
    if (len < 0 || len > 64 * 1024 * 1024) return false;
    size_t total = (size_t)len;
    size_t take = pending.size() > total ? total : pending.size();
    body.append(pending, 0, take);
    pending.erase(0, take);
    size_t need = total - take;
    while (need > 0) {
        char tmp[16384];
        int n = net_read(c, tmp, (int)(need > sizeof(tmp) ? sizeof(tmp) : need));
        if (n <= 0) return false;
        body.append(tmp, (size_t)n);
        need -= (size_t)n;
    }
    return true;
}

static bool parse_request(const std::string& head, HttpReq& req) {
    size_t eol = head.find("\r\n");
    if (eol == std::string::npos) return false;
    std::string line = head.substr(0, eol);
    if (line.size() > 8192) return false;
    size_t sp1 = line.find(' ');
    size_t sp2 = sp1 == std::string::npos ? std::string::npos : line.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) return false;
    req.method = line.substr(0, sp1);
    std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
    size_t q = target.find('?');
    if (q != std::string::npos) {
        req.path = target.substr(0, q);
        req.query = target.substr(q + 1);
    } else {
        req.path = target;
    }
    req.path = url_decode(req.path);
    if (req.path.empty() || req.path[0] != '/') return false;

    size_t pos = eol + 2;
    while (pos < head.size()) {
        size_t e = head.find("\r\n", pos);
        if (e == std::string::npos) return false;
        std::string h = head.substr(pos, e - pos);
        if (h.empty()) break;
        size_t colon = h.find(':');
        if (colon == std::string::npos || colon == 0) return false;
        std::string name = h.substr(0, colon);
        std::string val = h.substr(colon + 1);
        while (!val.empty() && (val[0] == ' ' || val[0] == '\t')) val.erase(0, 1);
        for (auto& ch : name) if (ch >= 'A' && ch <= 'Z') ch += 32;
        req.headers[name] = val;
        pos = e + 2;
    }
    auto cl = req.headers.find("content-length");
    if (cl != req.headers.end()) {
        if (cl->second.empty() || cl->second.size() > 15) return false;
        for (char ch : cl->second) if (ch < '0' || ch > '9') return false;
        req.contentLength = atoll(cl->second.c_str());
    }
    auto cn = req.headers.find("connection");
    if (cn != req.headers.end() && (ieq(cn->second, "close") || cn->second.find("close") != std::string::npos)) {
        req.keepAlive = false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Sessions / auth
// ---------------------------------------------------------------------------

static Session* session_by_token(const std::string& token) {
    if (token.empty()) return NULL;
    EnterCriticalSection(&g_lock);
    auto it = g_sessions.find(token);
    Session* s = NULL;
    if (it != g_sessions.end()) { s = it->second; s->grab(); }
    LeaveCriticalSection(&g_lock);
    return s;
}

static std::string session_token(const HttpReq& req) {
    auto it = req.headers.find("x-auth-token");
    if (it != req.headers.end()) return it->second;
    it = req.headers.find("cookie");
    if (it != req.headers.end()) {
        std::string c = it->second;
        size_t p = c.find("schat=");
        if (p != std::string::npos) {
            p += 6;
            size_t e = c.find(';', p);
            return c.substr(p, e == std::string::npos ? std::string::npos : e - p);
        }
    }
    // token in query (?token=...)
    if (!req.query.empty()) {
        std::string q = req.query;
        size_t p = q.find("token=");
        if (p != std::string::npos) {
            p += 6;
            size_t e = q.find('&', p);
            return url_decode(q.substr(p, e == std::string::npos ? std::string::npos : e - p));
        }
    }
    return "";
}

static void broadcast_json(const std::string& payload) {
    std::vector<Session*> targets;
    EnterCriticalSection(&g_lock);
    for (auto& kv : g_byNick) {
        Session* s = kv.second;
        if (s && s->wsAlive) { s->grab(); targets.push_back(s); }
    }
    LeaveCriticalSection(&g_lock);
    for (Session* s : targets) {
        EnterCriticalSection(&s->lock);
        NetConn* c = s->ws;
        bool bad = false;
        if (c) {
            std::string frame;
            uint64_t len = payload.size();
            frame.reserve(payload.size() + 10);
            if (len < 126) { frame += (char)0x81; frame += (char)len; }
            else if (len <= 0xFFFF) { frame += (char)0x81; frame += (char)126; frame += (char)((len >> 8) & 0xFF); frame += (char)(len & 0xFF); }
            else { frame += (char)0x81; frame += (char)127; for (int i = 7; i >= 0; i--) frame += (char)((len >> (i * 8)) & 0xFF); }
            frame += payload;
            bad = net_write(c, frame.data(), (int)frame.size()) < 0;
        }
        LeaveCriticalSection(&s->lock);
        if (bad) {
            SOCKET so = INVALID_SOCKET;
            EnterCriticalSection(&s->lock);
            so = s->sock;
            LeaveCriticalSection(&s->lock);
            if (so != INVALID_SOCKET) closesocket(so);
        }
        s->drop();
    }
}

static void notify_users() {
    Json j = Json::obj();
    j.put("op", Json::str("users"));
    Json onl = Json::arr();
    EnterCriticalSection(&g_lock);
    for (auto& kv : g_byNick) if (kv.second && kv.second->wsAlive) onl.push(Json::str(kv.second->nick));
    LeaveCriticalSection(&g_lock);
    j.put("online", onl);
    broadcast_json(json_dump(j));
}

static void notify_anns() {
    Json j = Json::obj();
    j.put("op", Json::str("anns"));
    broadcast_json(json_dump(j));
}

// Broadcast an ephemeral system notice (join/leave/restart/admin say) to all clients
static void broadcast_sys(const std::string& text) {
    Json j = Json::obj();
    j.put("op", Json::str("sys"));
    j.put("text", Json::str(text));
    broadcast_json(json_dump(j));
}

static void kick_session(Session* s) {
    SOCKET so = INVALID_SOCKET;
    EnterCriticalSection(&s->lock);
    so = s->sock;
    LeaveCriticalSection(&s->lock);
    if (so != INVALID_SOCKET) closesocket(so);
}

// ---------------------------------------------------------------------------
// Validation helpers
// ---------------------------------------------------------------------------

static bool valid_nick(const std::string& s) {
    if (s.empty() || s.size() > 96) return false;
    if (!utf8_valid(s)) return false;
    if (s.front() == ' ' || s.back() == ' ' || s.front() == '\t' || s.back() == '\t') return false;
    for (unsigned char ch : s) {
        if (ch < 0x20 || ch == 0x7F) return false;
    }
    return true;
}

static bool rate_ok(Session* s) {
    int64_t now = now_ms();
    EnterCriticalSection(&s->lock);
    std::vector<int64_t>& v = s->msgTimes;
    while (!v.empty() && v.front() <= now - 3000) v.erase(v.begin());
    bool ok = v.size() < 5;
    v.push_back(now);
    LeaveCriticalSection(&s->lock);
    return ok;
}

static bool take_upload_slot(Session* s) {
    EnterCriticalSection(&s->lock);
    if (s->uploads >= 2) { LeaveCriticalSection(&s->lock); return false; }
    s->uploads++;
    LeaveCriticalSection(&s->lock);
    return true;
}

static void release_upload_slot(Session* s) {
    EnterCriticalSection(&s->lock);
    if (s->uploads > 0) s->uploads--;
    LeaveCriticalSection(&s->lock);
}

// ---------------------------------------------------------------------------
// Message / blocks validation
// ---------------------------------------------------------------------------

struct MsgContent {
    bool ok = false;
    std::string err;
    Json blocks = Json::arr();
};

static MsgContent validate_blocks(const Json& j, Session* s, bool allowFile) {
    MsgContent mc;
    if (!j.is_arr()) { mc.err = "blocks must be array"; return mc; }
    if (j.a.empty() || j.a.size() > 24) { mc.err = "bad block count"; return mc; }
    int64_t totalText = 0;
    bool hasText = false, hasMedia = false;
    Json out = Json::arr();
    for (const Json& b : j.a) {
        if (!b.is_obj()) { mc.err = "bad block"; return mc; }
        const Json* t = b.get("t");
        if (!t || !t->is_str()) { mc.err = "bad block type"; return mc; }
        std::string typ = t->str_val();
        if (typ == "text") {
            const Json* d = b.get("d");
            if (!d || !d->is_str()) { mc.err = "bad text block"; return mc; }
            std::string txt = strip_controls(d->str_val());
            if (txt.size() > 8000) { mc.err = "text too long"; return mc; }
            if (!utf8_valid(txt)) { mc.err = "invalid utf8"; return mc; }
            totalText += (int64_t)txt.size();
            if (totalText > 12000) { mc.err = "text too long"; return mc; }
            Json nb = Json::obj();
            nb.put("t", Json::str("text"));
            nb.put("d", Json::str(txt));
            // @提及: m 数组, 只接受当前在线成员的昵称
            const Json* m = b.get("m");
            if (m && m->is_arr()) {
                if (m->a.empty() || m->a.size() > 20) { mc.err = "bad mentions"; return mc; }
                Json outM = Json::arr();
                EnterCriticalSection(&g_lock);
                for (const Json& mm : m->a) {
                    if (!mm.is_str()) { LeaveCriticalSection(&g_lock); mc.err = "bad mention"; return mc; }
                    std::string name = trim(strip_all_controls(mm.str_val()));
                    if (name.empty() || name.size() > 96 || !utf8_valid(name)) {
                        LeaveCriticalSection(&g_lock);
                        mc.err = "bad mention";
                        return mc;
                    }
                    auto it = g_byNick.find(tolower_ascii(name));
                    if (it == g_byNick.end() || !it->second || !it->second->wsAlive) {
                        LeaveCriticalSection(&g_lock);
                        mc.err = "mention not online";
                        return mc;
                    }
                    outM.push(Json::str(it->second->nick));
                }
                LeaveCriticalSection(&g_lock);
                nb.put("m", outM);
            }
            out.push(nb);
            if (!trim(txt).empty()) hasText = true;
        } else if (typ == "img") {
            const Json* id = b.get("id");
            if (!id || !id->is_int() || id->int_val() <= 0) { mc.err = "bad img id"; return mc; }
            FileRec f;
            if (!db_file_get(id->int_val(), f) || f.kind != "image") { mc.err = "image not found"; return mc; }
            if (f.uploader != s->nick) { mc.err = "image not yours"; return mc; }
            if (now_s() - f.ts > (int64_t)kImageKeepDays * 86400) { mc.err = "image expired"; return mc; }
            Json nb = Json::obj();
            nb.put("t", Json::str("img"));
            nb.put("id", Json::integer(f.id));
            out.push(nb);
            hasMedia = true;
        } else if (typ == "file" && allowFile) {
            const Json* id = b.get("id");
            if (!id || !id->is_int() || id->int_val() <= 0) { mc.err = "bad file id"; return mc; }
            FileRec f;
            if (!db_file_get(id->int_val(), f) || f.kind != "file") { mc.err = "file not found"; return mc; }
            if (f.uploader != s->nick) { mc.err = "file not yours"; return mc; }
            if (now_s() - f.ts > (int64_t)kFileKeepDays * 86400) { mc.err = "file expired"; return mc; }
            Json nb = Json::obj();
            nb.put("t", Json::str("file"));
            nb.put("id", Json::integer(f.id));
            nb.put("name", Json::str(f.orig));
            nb.put("size", Json::integer(f.size));
            out.push(nb);
            hasMedia = true;
        } else {
            mc.err = "unknown block type";
            return mc;
        }
    }
    if (!hasText && !hasMedia) { mc.err = "empty message"; return mc; }
    mc.ok = true;
    mc.blocks = out;
    return mc;
}

// ---------------------------------------------------------------------------
// API handlers
// ---------------------------------------------------------------------------

static bool valid_rel_path(const std::string& rel) {
    // files/YYYY-MM-DD/<32hex>.<1-5 alnum ext>
    if (rel.size() < 6 + 10 + 1 + 32 + 1 + 1) return false;
    if (rel.size() > 6 + 10 + 1 + 32 + 1 + 5) return false;
    if (rel.compare(0, 6, "files/") != 0) return false;
    for (int i = 6; i < 16; i++) {
        char ch = rel[i];
        if (!(ch == '-' || (ch >= '0' && ch <= '9'))) return false;
    }
    if (rel[16] != '/') return false;
    for (int i = 17; i < 49; i++) {
        char ch = rel[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
    }
    if (rel[49] != '.') return false;
    for (size_t i = 50; i < rel.size(); i++) {
        char ch = rel[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))) return false;
    }
    return true;
}

static void handle_api_login(NetConn* c, const HttpReq& req, const std::string& body) {
    bool ok = false;
    Json j = json_parse(body, &ok);
    if (!ok || !j.is_obj()) { response_json(c, 400, err_json("bad json")); return; }

    const Json* tok = j.get("token");
    if (tok && tok->is_str()) {
        Session* s = session_by_token(tok->str_val());
        if (!s) { response_json(c, 401, err_json("session expired")); return; }
        Json r = Json::obj();
        r.put("ok", Json::boolean(true));
        r.put("token", Json::str(s->token));
        r.put("nick", Json::str(s->nick));
        r.put("admin", Json::boolean(s->admin));
        r.put("reconnect", Json::boolean(true));
        Json sv = Json::obj();
        sv.put("name", Json::str(g_serverName));
        sv.put("port", Json::integer(g_port));
        r.put("server", sv);
        std::string resp = json_dump(r);
        s->drop();
        response(c, 200, "application/json; charset=utf-8", resp.data(), resp.size(), true);
        return;
    }

    const Json* nick = j.get("nick");
    if (!nick || !nick->is_str()) { response_json(c, 400, err_json("missing nick")); return; }
    std::string name = trim(strip_all_controls(nick->str_val()));
    if (!valid_nick(name)) { response_json(c, 400, err_json("昵称不合法(1-24字符,不含控制字符)")); return; }
    std::string lower = tolower_ascii(name);

    bool admin = false;
    if (lower == "admin") {
        const Json* pass = j.get("pass");
        if (!pass || !pass->is_str()) { response_json(c, 403, err_json("请输入服主密码")); return; }
        if (pass->str_val() != g_adminPass) { response_json(c, 403, err_json("密码错误")); return; }
        admin = true;
    }

    Session* s = new Session();
    s->token = rand_hex(16);
    s->nick = name;
    s->admin = admin;
    s->lastSeen = now_s();
    InitializeCriticalSection(&s->lock);

    EnterCriticalSection(&g_lock);
    auto it = g_byNick.find(lower);
    if (it != g_byNick.end() && it->second && it->second->wsAlive) {
        LeaveCriticalSection(&g_lock);
        DeleteCriticalSection(&s->lock);
        delete s;
        response_json(c, 409, err_json("该昵称已在线"));
        return;
    }
    g_sessions[s->token] = s;
    g_byNick[lower] = s;
    LeaveCriticalSection(&g_lock);

    std::vector<MsgRec> recent;
    db_recent_messages(g_dataDir, 50, recent);

    Json r = Json::obj();
    r.put("ok", Json::boolean(true));
    r.put("token", Json::str(s->token));
    r.put("nick", Json::str(name));
    r.put("admin", Json::boolean(admin));
    Json sv = Json::obj();
    sv.put("name", Json::str(g_serverName));
    sv.put("port", Json::integer(g_port));
    r.put("server", sv);
    Json onl = Json::arr();
    EnterCriticalSection(&g_lock);
    for (auto& kv : g_byNick) if (kv.second->wsAlive) onl.push(Json::str(kv.second->nick));
    LeaveCriticalSection(&g_lock);
    r.put("online", onl);
    Json rec = Json::arr();
    for (auto& m : recent) {
        Json x = Json::obj();
        x.put("id", Json::integer(m.id));
        x.put("mid", Json::str(m.mid));
        x.put("from", Json::str(m.sender));
        x.put("ts", Json::integer(m.ts));
        x.put("content", Json::str(m.content));
        rec.push(x);
    }
    r.put("recent", rec);
    std::string resp = json_dump(r);

    std::string head = "HTTP/1.1 200 OK\r\n";
    head += "Content-Type: application/json; charset=utf-8\r\n";
    head += "Content-Length: " + std::to_string(resp.size()) + "\r\n";
    head += "Connection: keep-alive\r\n";
    head += "Access-Control-Allow-Origin: *\r\n";
    head += "Set-Cookie: schat=" + s->token + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=2592000\r\n";
    head += "X-Content-Type-Options: nosniff\r\n";
    head += "Cache-Control: no-store\r\n";
    head += "\r\n";
    std::string out = head + resp;
    net_write(c, out.data(), (int)out.size());

    notify_users();
}

static void handle_api_logout(NetConn* c, const HttpReq& req, std::string& pending) {
    // Always consume the request body (the web UI sends "{}"). If it is left
    // unread (e.g. 401 early return), the leftover bytes corrupt the next
    // request on this keep-alive connection -> spurious "HTTP 405" on login.
    if (req.contentLength > 0) {
        std::string dummy;
        if (!read_body(c, pending, dummy, req.contentLength)) return;
    }
    Session* s = session_by_token(session_token(req));
    if (!s) { response_json(c, 401, err_json("no session")); return; }
    std::string nick = s->nick; // copy before drop
    EnterCriticalSection(&g_lock);
    g_sessions.erase(s->token);
    auto it = g_byNick.find(tolower_ascii(s->nick));
    if (it != g_byNick.end() && it->second == s) g_byNick.erase(it);
    LeaveCriticalSection(&g_lock);
    kick_session(s);
    s->drop();
    response_json(c, 200, ok_json());
    notify_users();
    broadcast_sys(nick + " 离开了聊天室");
}

static void handle_api_state(NetConn* c, const HttpReq& req) {
    Session* s = session_by_token(session_token(req));
    if (!s) { response_json(c, 401, err_json("no session")); return; }
    Json r = Json::obj();
    r.put("ok", Json::boolean(true));
    Json me = Json::obj();
    me.put("nick", Json::str(s->nick));
    me.put("admin", Json::boolean(s->admin));
    r.put("me", me);
    Json sv = Json::obj();
    sv.put("name", Json::str(g_serverName));
    sv.put("port", Json::integer(g_port));
    r.put("server", sv);
    Json onl = Json::arr();
    EnterCriticalSection(&g_lock);
    for (auto& kv : g_byNick) if (kv.second->wsAlive) onl.push(Json::str(kv.second->nick));
    LeaveCriticalSection(&g_lock);
    r.put("online", onl);
    std::vector<MsgRec> recent;
    db_recent_messages(g_dataDir, 50, recent);
    Json rec = Json::arr();
    for (auto& m : recent) {
        Json x = Json::obj();
        x.put("id", Json::integer(m.id));
        x.put("mid", Json::str(m.mid));
        x.put("from", Json::str(m.sender));
        x.put("ts", Json::integer(m.ts));
        x.put("content", Json::str(m.content));
        rec.push(x);
    }
    r.put("recent", rec);
    s->drop();
    response_json(c, 200, r);
}

static void handle_api_ann_list(NetConn* c, const HttpReq& req) {
    Session* s = session_by_token(session_token(req));
    if (!s) { response_json(c, 401, err_json("no session")); return; }
    std::vector<AnnRec> list;
    db_ann_list(list);
    Json arr = Json::arr();
    for (auto& a : list) {
        Json x = Json::obj();
        x.put("id", Json::integer(a.id));
        x.put("author", Json::str(a.author));
        x.put("title", Json::str(a.title));
        x.put("content", Json::str(a.content));
        x.put("ts", Json::integer(a.ts));
        x.put("mine", Json::boolean(a.author == s->nick));
        x.put("admin", Json::boolean(s->admin));
        arr.push(x);
    }
    s->drop();
    Json r = Json::obj();
    r.put("ok", Json::boolean(true));
    r.put("list", arr);
    response_json(c, 200, r);
}

static void handle_api_ann_create(NetConn* c, const HttpReq& req, const std::string& body) {
    Session* s = session_by_token(session_token(req));
    if (!s) { response_json(c, 401, err_json("no session")); return; }
    bool ok = false;
    Json j = json_parse(body, &ok);
    if (!ok || !j.is_obj()) { s->drop(); response_json(c, 400, err_json("bad json")); return; }
    const Json* title = j.get("title");
    const Json* content = j.get("content");
    if (!title || !title->is_str() || !content || !content->is_str()) { s->drop(); response_json(c, 400, err_json("missing fields")); return; }
    std::string t = trim(strip_controls(title->str_val()));
    std::string ct = trim(strip_controls(content->str_val()));
    if (t.empty() || t.size() > 120) { s->drop(); response_json(c, 400, err_json("标题1-60字符")); return; }
    if (ct.empty() || ct.size() > 20000) { s->drop(); response_json(c, 400, err_json("内容过长")); return; }
    if (!utf8_valid(t) || !utf8_valid(ct)) { s->drop(); response_json(c, 400, err_json("invalid utf8")); return; }
    int64_t id = 0;
    if (!db_ann_insert(s->nick, t, ct, now_s(), id)) { s->drop(); response_json(c, 500, err_json("db error")); return; }
    s->drop();
    Json r = ok_json();
    r.put("id", Json::integer(id));
    response_json(c, 200, r);
    notify_anns();
}

static void handle_api_ann_update(NetConn* c, const HttpReq& req, const std::string& body, int64_t id) {
    Session* s = session_by_token(session_token(req));
    if (!s) { response_json(c, 401, err_json("no session")); return; }
    AnnRec a;
    if (!db_ann_get(id, a)) { s->drop(); response_json(c, 404, err_json("公告不存在")); return; }
    if (a.author != s->nick && !s->admin) { s->drop(); response_json(c, 403, err_json("只能修改自己的公告")); return; }
    bool ok = false;
    Json j = json_parse(body, &ok);
    if (!ok || !j.is_obj()) { s->drop(); response_json(c, 400, err_json("bad json")); return; }
    const Json* title = j.get("title");
    const Json* content = j.get("content");
    if (!title || !title->is_str() || !content || !content->is_str()) { s->drop(); response_json(c, 400, err_json("missing fields")); return; }
    std::string t = trim(strip_controls(title->str_val()));
    std::string ct = trim(strip_controls(content->str_val()));
    if (t.empty() || t.size() > 120) { s->drop(); response_json(c, 400, err_json("标题1-60字符")); return; }
    if (ct.empty() || ct.size() > 20000) { s->drop(); response_json(c, 400, err_json("内容过长")); return; }
    if (!db_ann_update(id, t, ct)) { s->drop(); response_json(c, 500, err_json("db error")); return; }
    s->drop();
    response_json(c, 200, ok_json());
    notify_anns();
}

static void handle_api_ann_delete(NetConn* c, const HttpReq& req, std::string& pending, int64_t id) {
    // drain any request body so it cannot leak into the next request
    if (req.contentLength > 0) {
        std::string dummy;
        if (!read_body(c, pending, dummy, req.contentLength)) return;
    }
    Session* s = session_by_token(session_token(req));
    if (!s) { response_json(c, 401, err_json("no session")); return; }
    AnnRec a;
    if (!db_ann_get(id, a)) { s->drop(); response_json(c, 404, err_json("公告不存在")); return; }
    if (a.author != s->nick && !s->admin) { s->drop(); response_json(c, 403, err_json("只能删除自己的公告")); return; }
    db_ann_delete(id);
    s->drop();
    response_json(c, 200, ok_json());
    notify_anns();
}

static const std::vector<std::string>* kind_exts(const std::string& kind) {
    return kind == "image" ? &kImageExts : kind == "file" ? &kFileExts : NULL;
}

static void handle_api_upload(NetConn* c, const HttpReq& req, const std::string& kind, std::string& pending) {
    Session* s = session_by_token(session_token(req));
    if (!s) { response_json(c, 401, err_json("no session")); return; }
    if (!take_upload_slot(s)) { s->drop(); response_json(c, 429, err_json("上传任务过多")); return; }

    std::string orig;
    auto it = req.headers.find("x-upload-name");
    if (it == req.headers.end()) { release_upload_slot(s); s->drop(); response_json(c, 400, err_json("missing filename")); return; }
    orig = url_decode(strip_all_controls(it->second));
    size_t slash = orig.find_last_of("/\\");
    if (slash != std::string::npos) orig = orig.substr(slash + 1);
    orig = trim(orig);
    if (orig.empty() || orig.size() > 200) { release_upload_slot(s); s->drop(); response_json(c, 400, err_json("bad filename")); return; }

    const std::vector<std::string>* exts = kind_exts(kind);
    if (!exts || !ext_in_list(orig, *exts)) {
        release_upload_slot(s); s->drop();
        response_json(c, 400, err_json("不支持的文件类型: " + lower_ext(orig)));
        return;
    }
    int64_t cap = kind == "image" ? kMaxImage : kMaxFile;
    if (req.contentLength < 0 || req.contentLength > cap) {
        release_upload_slot(s); s->drop();
        response_json(c, 413, err_json("文件大小超限"));
        return;
    }
    if (req.contentLength <= 0) {
        release_upload_slot(s); s->drop();
        response_json(c, 400, err_json("empty upload"));
        return;
    }

    std::string ext = lower_ext(orig);
    std::string tmp = g_dataDir + "\\tmp\\" + rand_hex(16) + ".part";
    FILE* f = NULL;
    if (fopen_s(&f, tmp.c_str(), "wb") != 0 || !f) {
        release_upload_slot(s); s->drop();
        response_json(c, 500, err_json("disk error"));
        return;
    }
    char buf[65536];
    int64_t left = req.contentLength;
    bool fail = false;
    // consume buffered body bytes first
    if (!pending.empty()) {
        size_t take = pending.size() > (size_t)left ? (size_t)left : pending.size();
        if (fwrite(pending.data(), 1, take, f) != take) { fail = true; }
        else {
            pending.erase(0, take);
            left -= (int64_t)take;
        }
    }
    while (left > 0 && !fail) {
        int want = left > (int64_t)sizeof(buf) ? (int)sizeof(buf) : (int)left;
        int n = net_read(c, buf, want);
        if (n <= 0) { fail = true; break; }
        if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) { fail = true; break; }
        left -= n;
    }
    fclose(f);
    if (fail) {
        DeleteFileA(tmp.c_str());
        release_upload_slot(s); s->drop();
        return; // connection broken, no response
    }

    std::string today = date_str(now_s());
    std::string rel = "files/" + today + "/" + rand_hex(16) + "." + ext;
    std::string dest = g_dataDir + "\\" + rel;
    if (!mkdirs(g_dataDir + "\\files\\" + today)) {
        DeleteFileA(tmp.c_str());
        release_upload_slot(s); s->drop();
        response_json(c, 500, err_json("mkdir error"));
        return;
    }
    if (!MoveFileA(tmp.c_str(), dest.c_str())) {
        DeleteFileA(tmp.c_str());
        release_upload_slot(s); s->drop();
        response_json(c, 500, err_json("move error"));
        return;
    }
    FileRec fr;
    fr.rel = rel;
    fr.orig = orig;
    fr.size = req.contentLength;
    fr.ext = ext;
    fr.uploader = s->nick;
    fr.kind = kind;
    fr.ts = now_s();
    int64_t id = 0;
    if (!db_file_insert(fr, id)) {
        DeleteFileA(dest.c_str());
        release_upload_slot(s); s->drop();
        response_json(c, 500, err_json("db error"));
        return;
    }
    release_upload_slot(s);
    s->drop();
    Json r = ok_json();
    r.put("id", Json::integer(id));
    r.put("size", Json::integer(fr.size));
    r.put("ext", Json::str(ext));
    r.put("orig", Json::str(orig));
    response_json(c, 200, r);
}

static void handle_file_download(NetConn* c, const HttpReq& req, const std::string& idStr) {
    Session* s = session_by_token(session_token(req));
    if (!s) { response_status(c, 401); return; }
    int64_t id = parse_id(idStr);
    if (id <= 0) { s->drop(); response_status(c, 404); return; }
    FileRec f;
    if (!db_file_get(id, f)) { s->drop(); response_status(c, 404); return; }
    int64_t now = now_s();
    int keep = f.kind == "image" ? kImageKeepDays : kFileKeepDays;
    if (now - f.ts > (int64_t)keep * 86400 || !valid_rel_path(f.rel)) { s->drop(); response_status(c, 404); return; }
    std::string path = g_dataDir + "\\" + f.rel;
    FILE* fp = NULL;
    if (fopen_s(&fp, path.c_str(), "rb") != 0 || !fp) { s->drop(); response_status(c, 404); return; }
    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    bool dl = req.query.find("d=1") != std::string::npos;
    std::string safe = sanitize_header_filename(f.orig);
    std::string cd = dl ? "attachment" : "inline";
    cd += "; filename=\"" + safe + "\"; filename*=UTF-8''" + url_encode(f.orig);

    std::string head = "HTTP/1.1 200 OK\r\n";
    head += "Content-Type: " + content_type_for_ext(f.ext) + "\r\n";
    head += "Content-Length: " + std::to_string(fsz > 0 ? fsz : 0) + "\r\n";
    head += "Content-Disposition: " + cd + "\r\n";
    head += "Connection: keep-alive\r\n";
    head += "X-Content-Type-Options: nosniff\r\n";
    head += "Cache-Control: private, max-age=300\r\n";
    head += "\r\n";
    if (net_write(c, head.data(), (int)head.size()) < 0) {
        fclose(fp);
        s->drop();
        return;
    }
    char buf[65536];
    size_t rd;
    while ((rd = fread(buf, 1, sizeof(buf), fp)) > 0) {
        if (net_write(c, buf, (int)rd) < 0) break;
    }
    fclose(fp);
    s->drop();
}

// ---------------------------------------------------------------------------
// WebSocket
// ---------------------------------------------------------------------------

static bool ws_handshake(NetConn* c, const HttpReq& req) {
    auto it = req.headers.find("sec-websocket-key");
    if (it == req.headers.end() || it->second.size() > 256) return false;
    std::string key = it->second + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    unsigned char digest[20];
    sha1((const unsigned char*)key.data(), key.size(), digest);
    std::string accept = base64_encode(digest, 20);
    std::string resp = "HTTP/1.1 101 Switching Protocols\r\n"
                       "Upgrade: websocket\r\n"
                       "Connection: Upgrade\r\n"
                       "Sec-WebSocket-Accept: " + accept + "\r\n"
                       "\r\n";
    return net_write(c, resp.data(), (int)resp.size()) >= 0;
}

static int ws_read_frame(NetConn* c, int& opcode, std::string& payload) {
    // returns 1 on data frame, 0 on close, -1 on error
    payload.clear();
    unsigned char hdr[2];
    std::string acc;
    size_t accLen = 0;
    int fragOpcode = -1;
    for (;;) {
        if (!read_exact(c, (char*)hdr, 2)) return -1;
        bool fin = (hdr[0] & 0x80) != 0;
        int op = hdr[0] & 0x0F;
        bool masked = (hdr[1] & 0x80) != 0;
        uint64_t len = hdr[1] & 0x7F;
        if (len == 126) {
            unsigned char b[2];
            if (!read_exact(c, (char*)b, 2)) return -1;
            len = ((uint64_t)b[0] << 8) | b[1];
        } else if (len == 127) {
            unsigned char b[8];
            if (!read_exact(c, (char*)b, 8)) return -1;
            len = 0;
            for (int i = 0; i < 8; i++) len = (len << 8) | b[i];
        }
        if (!masked) return -1;
        if (op != 0 && op != 1 && op != 2 && op != 8 && op != 9 && op != 10) return -1;
        unsigned char mask[4];
        if (!read_exact(c, (char*)mask, 4)) return -1;

        if (op == 8) {
            if (len > 125) return -1;
            std::vector<char> tmp((size_t)len);
            if (len > 0 && !read_exact(c, tmp.data(), (int)len)) return -1;
            unsigned char out[2] = { 0x88, 0x00 };
            if (net_write(c, (const char*)out, 2) < 0) return -1;
            return 0;
        }
        if (op == 9) {
            if (len > 125) return -1;
            std::vector<char> tmp((size_t)len);
            if (len > 0) {
                if (!read_exact(c, tmp.data(), (int)len)) return -1;
                for (size_t i = 0; i < tmp.size(); i++) tmp[i] ^= mask[i & 3];
            }
            std::string pong;
            pong += (char)0x8A;
            pong += (char)len;
            if (len > 0) pong.append(tmp.data(), tmp.size());
            if (net_write(c, pong.data(), (int)pong.size()) < 0) return -1;
            continue;
        }
        if (op == 10) {
            if (len > 125) return -1;
            std::vector<char> tmp((size_t)len);
            if (len > 0 && !read_exact(c, tmp.data(), (int)len)) return -1;
            continue;
        }
        if (op == 1 || op == 2) fragOpcode = op;
        if (op == 0 && fragOpcode < 0) return -1;
        if (len > 1024 * 1024 || accLen + len > 1024 * 1024) return -1;
        std::string data((size_t)len, '\0');
        if (len > 0) {
            if (!read_exact(c, &data[0], (int)len)) return -1;
            for (size_t i = 0; i < data.size(); i++) data[i] ^= mask[i & 3];
        }
        acc += data;
        accLen += (size_t)len;
        if (fin) {
            int realOp = fragOpcode;
            fragOpcode = -1;
            if (realOp == 1) {
                if (!utf8_valid(acc)) return -1;
                opcode = 1;
                payload = acc;
                return 1;
            }
            if (realOp == 2) {
                opcode = 2;
                payload = acc;
                return 1;
            }
            continue;
        }
    }
}

static bool ws_send_text(NetConn* c, const std::string& text) {
    std::string frame;
    uint64_t len = text.size();
    frame.reserve(text.size() + 10);
    if (len < 126) {
        frame += (char)0x81;
        frame += (char)len;
    } else if (len <= 0xFFFF) {
        frame += (char)0x81;
        frame += (char)126;
        frame += (char)((len >> 8) & 0xFF);
        frame += (char)(len & 0xFF);
    } else {
        frame += (char)0x81;
        frame += (char)127;
        for (int i = 7; i >= 0; i--) frame += (char)((len >> (i * 8)) & 0xFF);
    }
    frame += text;
    return net_write(c, frame.data(), (int)frame.size()) >= 0;
}

static void ws_send_err(NetConn* c, const std::string& msg) {
    Json j = Json::obj();
    j.put("op", Json::str("err"));
    j.put("msg", Json::str(msg));
    ws_send_text(c, json_dump(j));
}

static void handle_ws_connection(NetConn* c, Session* s, SOCKET raw) {
    s->grab();
    // If this session already has a live WS (e.g. stale connection after reconnect),
    // kick the old socket; the old thread will see s->ws != its conn and exit quietly.
    SOCKET old = INVALID_SOCKET;
    EnterCriticalSection(&s->lock);
    if (s->wsAlive && s->ws && s->ws != c) old = s->sock;
    s->ws = c;
    s->sock = raw;
    s->wsAlive = true;
    LeaveCriticalSection(&s->lock);
    if (old != INVALID_SOCKET) closesocket(old);

    // (Re)join the online registry. A session restored via token (page refresh)
    // is no longer in g_byNick; without this it would never receive broadcasts.
    EnterCriticalSection(&g_lock);
    {
        auto it = g_byNick.find(tolower_ascii(s->nick));
        if (it != g_byNick.end() && it->second != s && it->second && it->second->wsAlive) {
            // same nick, different live session: kick it
            SOCKET other = INVALID_SOCKET;
            EnterCriticalSection(&it->second->lock);
            other = it->second->sock;
            LeaveCriticalSection(&it->second->lock);
            if (other != INVALID_SOCKET) closesocket(other);
        }
        g_byNick[tolower_ascii(s->nick)] = s;
    }
    LeaveCriticalSection(&g_lock);

    Json snap = Json::obj();
    snap.put("op", Json::str("snap"));
    snap.put("you", Json::str(s->nick));
    snap.put("admin", Json::boolean(s->admin));
    Json sv = Json::obj();
    sv.put("name", Json::str(g_serverName));
    sv.put("port", Json::integer(g_port));
    snap.put("server", sv);
    Json onl = Json::arr();
    EnterCriticalSection(&g_lock);
    for (auto& kv : g_byNick) if (kv.second && kv.second->wsAlive) onl.push(Json::str(kv.second->nick));
    LeaveCriticalSection(&g_lock);
    snap.put("online", onl);
    ws_send_text(c, json_dump(snap));
    notify_users();
    broadcast_sys(s->nick + " 加入了聊天室");

    int opcode = 0;
    std::string payload;
    for (;;) {
        int r = ws_read_frame(c, opcode, payload);
        if (r <= 0) break;
        if (opcode == 2) continue;
        EnterCriticalSection(&s->lock);
        s->lastSeen = now_s();
        LeaveCriticalSection(&s->lock);
        bool ok = false;
        Json j = json_parse(payload, &ok);
        if (!ok || !j.is_obj()) continue;
        const Json* op = j.get("op");
        if (!op || !op->is_str()) continue;
        std::string o = op->str_val();
        if (o == "ping") {
            Json p = Json::obj();
            p.put("op", Json::str("pong"));
            ws_send_text(c, json_dump(p));
            continue;
        }
        if (o == "msg" || o == "file") {
            if (!rate_ok(s)) { ws_send_err(c, "消息发送太频繁"); continue; }
            const Json* mid = j.get("mid");
            if (!mid || !mid->is_str() || !hex_valid(mid->str_val()) || mid->str_val().size() > 64) continue;
            const Json* blocks = j.get("blocks");
            if (!blocks) continue;
            MsgContent mc = validate_blocks(*blocks, s, o == "file");
            if (!mc.ok) { ws_send_err(c, mc.err); continue; }
            int64_t id = 0;
            if (!db_insert_message(g_dataDir, mid->str_val(), s->nick, json_dump(mc.blocks), now_s(), id)) {
                ws_send_err(c, "db error");
                continue;
            }
            Json b = Json::obj();
            b.put("op", Json::str(o));
            b.put("id", Json::integer(id));
            b.put("mid", Json::str(mid->str_val()));
            b.put("from", Json::str(s->nick));
            b.put("blocks", mc.blocks);
            b.put("ts", Json::integer(now_s()));
            std::string out = json_dump(b);

            // ack to sender
            Json ackj = Json::obj();
            ackj.put("op", Json::str("ack"));
            ackj.put("mid", Json::str(mid->str_val()));
            ws_send_text(c, json_dump(ackj));

            std::vector<Session*> targets;
            EnterCriticalSection(&g_lock);
            for (auto& kv : g_byNick) {
                Session* t = kv.second;
                if (t && t->wsAlive) { t->grab(); targets.push_back(t); }
            }
            LeaveCriticalSection(&g_lock);
            for (Session* t : targets) {
                bool bad = false;
                EnterCriticalSection(&t->lock);
                if (t->ws) bad = !ws_send_text(t->ws, out);
                LeaveCriticalSection(&t->lock);
                if (bad) kick_session(t);
                t->drop();
            }
            continue;
        }
    }

    // Only the connection that currently owns the session cleans up its state;
    // stale connections that were replaced just exit without touching anything.
    EnterCriticalSection(&s->lock);
    bool isMine = (s->ws == c);
    if (isMine) {
        s->wsAlive = false;
        s->ws = NULL;
        s->sock = INVALID_SOCKET;
    }
    LeaveCriticalSection(&s->lock);
    if (isMine) {
        EnterCriticalSection(&g_lock);
        auto it = g_byNick.find(tolower_ascii(s->nick));
        if (it != g_byNick.end() && it->second == s) g_byNick.erase(it);
        bool last = g_sessions.find(s->token) != g_sessions.end();
        LeaveCriticalSection(&g_lock);
        if (last) {
            notify_users();
            broadcast_sys(s->nick + " 离开了聊天室");
        }
    }
    s->drop();
}

// ---------------------------------------------------------------------------
// Static files
// ---------------------------------------------------------------------------

static std::string res_content_type(const std::string& url) {
    if (url == "/") return "text/html; charset=utf-8";
    if (url.size() > 3 && url.compare(url.size() - 3, 3, ".js") == 0) return "text/javascript; charset=utf-8";
    if (url.size() > 4 && url.compare(url.size() - 4, 4, ".css") == 0) return "text/css; charset=utf-8";
    if (url.size() > 4 && url.compare(url.size() - 4, 4, ".mp3") == 0) return "audio/mpeg";
    if (url.size() > 5 && url.compare(url.size() - 5, 5, ".woff") == 0) return "font/woff";
    return "application/octet-stream";
}

static void serve_static(NetConn* c, const std::string& path) {
    for (int i = 0; i < g_res_count; i++) {
        if (path == g_res[i].url) {
            response(c, 200, res_content_type(g_res[i].url), g_res[i].data, g_res[i].len, false);
            return;
        }
    }
    response_status(c, 404);
}

// ---------------------------------------------------------------------------
// Connection thread
// ---------------------------------------------------------------------------

static void connection_thread(SOCKET raw) {
    int tmo = 45000;
    setsockopt(raw, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof(tmo));
    int stmo = 5000;
    setsockopt(raw, SOL_SOCKET, SO_SNDTIMEO, (const char*)&stmo, sizeof(stmo));
    int on = 1;
    setsockopt(raw, IPPROTO_TCP, TCP_NODELAY, (const char*)&on, sizeof(on));

    NetConn* c = net_accept(raw);
    if (!c) return;

    std::string pending;
    for (int reqCount = 0; reqCount < 200; reqCount++) {
        std::string head;
        if (!read_request_head(c, head, pending)) break;
        HttpReq req;
        if (!parse_request(head, req)) {
            response_status(c, 400);
            break;
        }

        bool isWs = req.path == "/ws";
        if (isWs) {
            auto up = req.headers.find("upgrade");
            auto key = req.headers.find("sec-websocket-key");
            if (up == req.headers.end() || key == req.headers.end() || !ieq(up->second, "websocket")) {
                response_status(c, 400);
                break;
            }
            Session* sess = session_by_token(session_token(req));
            if (!sess) {
                response_status(c, 401);
                break;
            }
            if (!ws_handshake(c, req)) { sess->drop(); break; }
            handle_ws_connection(c, sess, raw);
            sess->drop();
            break;
        }

        if (req.method == "GET") {
            if (req.path == "/") { serve_static(c, "/"); continue; }
            if (req.path == "/app.js" || req.path == "/style.css" || req.path == "/sound.mp3" || req.path.compare(0, 11, "/resources/") == 0) {
                serve_static(c, req.path);
                continue;
            }
            if (req.path == "/favicon.ico") { response_status(c, 204); continue; }
            if (req.path == "/api/state") { handle_api_state(c, req); continue; }
            if (req.path == "/api/announcements") { handle_api_ann_list(c, req); continue; }
            if (req.path.compare(0, 3, "/f/") == 0) {
                handle_file_download(c, req, req.path.substr(3));
                continue;
            }
            response_status(c, 404);
            continue;
        }

        if (req.method == "POST") {
            if (req.path == "/api/login") {
                if (req.contentLength < 0 || req.contentLength > 1024 * 1024) { response_status(c, 413); break; }
                std::string body;
                if (!read_body(c, pending, body, req.contentLength)) break;
                handle_api_login(c, req, body);
                continue;
            }
            if (req.path == "/api/logout") { handle_api_logout(c, req, pending); continue; }
            if (req.path == "/api/announcements") {
                if (req.contentLength < 0 || req.contentLength > 1024 * 1024) { response_status(c, 413); break; }
                std::string body;
                if (!read_body(c, pending, body, req.contentLength)) break;
                handle_api_ann_create(c, req, body);
                continue;
            }
            if (req.path == "/api/upload/image" || req.path == "/api/upload/file") {
                std::string kind = req.path == "/api/upload/image" ? "image" : "file";
                int64_t cap = kind == "image" ? kMaxImage : kMaxFile;
                if (req.contentLength < 0 || req.contentLength > cap) {
                    response_json(c, 413, err_json("文件大小超限"));
                    break; // oversized body must not stay in the connection buffer
                }
                handle_api_upload(c, req, kind, pending);
                continue;
            }
            if (req.contentLength > 0) break; // unread body would corrupt the next request
            response_status(c, 404);
            continue;
        }

        if (req.method == "PUT") {
            if (req.path.compare(0, 19, "/api/announcements/") == 0) {
                int64_t id = parse_id(req.path.substr(19));
                if (id <= 0) { response_status(c, 404); continue; }
                if (req.contentLength < 0 || req.contentLength > 1024 * 1024) { response_status(c, 413); break; }
                std::string body;
                if (!read_body(c, pending, body, req.contentLength)) break;
                handle_api_ann_update(c, req, body, id);
                continue;
            }
            if (req.contentLength > 0) break; // unread body would corrupt the next request
            response_status(c, 404);
            continue;
        }

        if (req.method == "DELETE") {
            if (req.path.compare(0, 19, "/api/announcements/") == 0) {
                int64_t id = parse_id(req.path.substr(19));
                if (id <= 0) { response_status(c, 404); continue; }
                handle_api_ann_delete(c, req, pending, id);
                continue;
            }
            if (req.contentLength > 0) break; // unread body would corrupt the next request
            response_status(c, 404);
            continue;
        }

        if (req.method == "OPTIONS") {
            // CORS preflight (covers proxies/extensions/cross-origin setups)
            std::string head = "HTTP/1.1 204 No Content\r\n";
            head += "Access-Control-Allow-Origin: *\r\n";
            head += "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n";
            head += "Access-Control-Allow-Headers: Content-Type, X-Auth-Token, X-Upload-Name\r\n";
            head += "Access-Control-Max-Age: 86400\r\n";
            head += "Connection: keep-alive\r\n\r\n";
            net_write(c, head.data(), (int)head.size());
            continue;
        }

        if (req.contentLength > 0) break; // unread body would corrupt the next request
        response_status(c, 405);
    }

    net_close(c);
}

// ---------------------------------------------------------------------------
// Console commands
// ---------------------------------------------------------------------------

static std::string acp_to_utf8(const std::string& s); // defined below (Server entry)

static void console_print_help() {
    printf("  ===== SChat 服务器命令 =====\n");
    printf("  help        显示本帮助\n");
    printf("  online      查看当前在线人数\n");
    printf("  list        列出当前在线用户\n");
    printf("  say <内容>  向所有用户发送系统提示\n");
    printf("  delete <a>  清除 a 天以前的聊天记录 (a=0..4)\n");
    printf("              a=0 时清除全部聊天数据, 清除后自动重启服务器\n");
    printf("  copyright   查看版本与版权信息\n");
    printf("  =============================\n");
}

static int console_count_online() {
    int n = 0;
    EnterCriticalSection(&g_lock);
    for (auto& kv : g_byNick) if (kv.second && kv.second->wsAlive) n++;
    LeaveCriticalSection(&g_lock);
    return n;
}

static void console_list_online() {
    std::vector<std::string> nicks;
    EnterCriticalSection(&g_lock);
    for (auto& kv : g_byNick) if (kv.second && kv.second->wsAlive) nicks.push_back(kv.second->nick);
    LeaveCriticalSection(&g_lock);
    if (nicks.empty()) { printf("  当前无人在线\n"); return; }
    printf("  当前在线 %d 人:\n", (int)nicks.size());
    for (size_t i = 0; i < nicks.size(); i++) printf("    %2d. %s\n", (int)(i + 1), nicks[i].c_str());
}

static bool restart_server() {
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessA(exe, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static void console_cmd_delete(int a) {
    if (a == 0) {
        int chat = db_sweep_chat(g_dataDir, 0);
        int files = db_sweep_files(0, 0);
        db_clean_tmp(g_dataDir, 0);
        printf("  已清除全部聊天数据: 聊天记录 %d 个数据库, 上传文件 %d 个, 临时文件已清空\n", chat, files);
        printf("  (公告与配置文件保留)\n");
    } else {
        int chat = db_sweep_chat(g_dataDir, a);
        printf("  已清除 %d 天以前的聊天记录, 共删除 %d 个数据库文件\n", a, chat);
    }
    printf("  正在自动重启服务器...\n");
    fflush(stdout);
    broadcast_sys("服务器需要重启 可能会要求重新登录");
    Sleep(500);
    if (restart_server()) {
        printf("  新进程已启动, 本进程即将退出\n");
        fflush(stdout);
        SOCKET ls = g_listener;
        g_listener = INVALID_SOCKET;
        if (ls != INVALID_SOCKET) closesocket(ls); // unblocks the accept loop
    } else {
        printf("  重启失败: 无法创建新进程, 请手动重启服务器\n");
        fflush(stdout);
    }
}

static DWORD WINAPI console_thread_fn(LPVOID) {
    printf("  输入 help 查看命令列表\n");
    printf("> ");
    fflush(stdout);
    char line[1024];
    while (fgets(line, sizeof(line), stdin)) {
        std::string s = trim(line);
        if (!s.empty()) {
            std::string cmd = s;
            std::string arg;
            size_t sp = s.find(' ');
            if (sp != std::string::npos) {
                cmd = s.substr(0, sp);
                arg = trim(s.substr(sp + 1));
            }
            if (cmd == "help") console_print_help();
            else if (cmd == "online") printf("  当前在线人数: %d\n", console_count_online());
            else if (cmd == "list") console_list_online();
            else if (cmd == "say") {
                std::string msg = strip_all_controls(arg);
                if (msg.empty()) printf("  用法: say <内容>  (向所有用户发送系统提示)\n");
                else if (msg.size() > 500) printf("  内容过长: 最多 500 字符\n");
                else { broadcast_sys(msg); printf("  已发送系统提示\n"); }
            }
            else if (cmd == "delete") {
                if (arg.empty()) {
                    printf("  用法: delete <a>  (a=0 清除全部, a=1..4 清除 a 天以前的聊天记录)\n");
                } else {
                    bool ok = !arg.empty() && arg.size() <= 4;
                    int a = 0;
                    if (ok) { for (char ch : arg) if (ch < '0' || ch > '9') { ok = false; break; } }
                    if (ok) a = atoi(arg.c_str());
                    if (!ok || a < 0 || a > 4) {
                        printf("  参数错误: a 必须为 0..4 的整数 (0=全部, 1..4=保留天数)\n");
                    } else {
                        console_cmd_delete(a);
                        if (g_listener == INVALID_SOCKET) return 0; // server is restarting
                    }
                }
            }
            else if (cmd == "copyright") {
                printf("  SChat 聊天室服务器\n");
                printf("  版本: %s\n", kVersion);
                printf("  版权: COPYRIGHT@WANGYQ 2026\n");
                printf("  服务器名称: %s\n", g_serverName.c_str());
                printf("  端口: %d\n", g_port);
                printf("  数据目录: %s\n", acp_to_utf8(g_dataDir).c_str());
            }
            else printf("  未知命令: %s (输入 help 查看帮助)\n", cmd.c_str());
        }
        if (g_listener == INVALID_SOCKET) return 0; // server is restarting
        printf("> ");
        fflush(stdout);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Background threads
// ---------------------------------------------------------------------------

static DWORD WINAPI keepalive_thread_fn(LPVOID) {
    for (;;) {
        Sleep(25000);
        std::string payload;
        {
            Json j = Json::obj();
            j.put("op", Json::str("ping"));
            payload = json_dump(j);
        }
        std::vector<Session*> targets;
        EnterCriticalSection(&g_lock);
        for (auto& kv : g_byNick) {
            Session* s = kv.second;
            if (s && s->wsAlive) { s->grab(); targets.push_back(s); }
        }
        LeaveCriticalSection(&g_lock);
        for (Session* s : targets) {
            bool bad = false;
            EnterCriticalSection(&s->lock);
            if (s->ws) bad = !ws_send_text(s->ws, payload);
            LeaveCriticalSection(&s->lock);
            if (bad) kick_session(s);
            s->drop();
        }
    }
}

static DWORD WINAPI cleanup_thread_fn(LPVOID) {
    for (;;) {
        Sleep(1800000); // 30 min
        db_sweep_chat(g_dataDir, kChatKeepDays);
        db_sweep_files(kImageKeepDays, kFileKeepDays);
        db_clean_tmp(g_dataDir, 86400);
        int64_t now = now_s();
        std::vector<std::string> stale;
        EnterCriticalSection(&g_lock);
        for (auto it = g_sessions.begin(); it != g_sessions.end();) {
            Session* s = it->second;
            bool remove = !s->wsAlive && now - s->lastSeen > 600;
            if (remove) {
                auto it2 = g_byNick.find(tolower_ascii(s->nick));
                if (it2 != g_byNick.end() && it2->second == s) g_byNick.erase(it2);
                stale.push_back(it->first);
                it = g_sessions.erase(it);
            } else {
                ++it;
            }
        }
        LeaveCriticalSection(&g_lock);
        for (auto& t : stale) {
            Session* s = session_by_token(t);
            if (s) s->drop();
        }
    }
}

// ---------------------------------------------------------------------------
// Server entry
// ---------------------------------------------------------------------------

// exeDir comes from GetModuleFileNameA (ACP bytes); console is UTF-8 -> convert for display
static std::string acp_to_utf8(const std::string& s) {
    int wlen = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, NULL, 0);
    if (wlen <= 0) return s;
    std::vector<wchar_t> w((size_t)wlen);
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, w.data(), wlen);
    int ulen = WideCharToMultiByte(CP_UTF8, 0, w.data(), -1, NULL, 0, NULL, NULL);
    if (ulen <= 0) return s;
    std::string out((size_t)ulen - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), -1, &out[0], ulen, NULL, NULL);
    return out;
}

static std::vector<std::string> local_ipv4s() {    std::vector<std::string> out;
    ULONG size = 0;
    if (GetAdaptersAddresses(AF_INET, 0, NULL, NULL, &size) != ERROR_BUFFER_OVERFLOW || size == 0) return out;
    std::vector<BYTE> buf(size);
    PIP_ADAPTER_ADDRESSES aa = (PIP_ADAPTER_ADDRESSES)buf.data();
    if (GetAdaptersAddresses(AF_INET, 0, NULL, aa, &size) != NO_ERROR) return out;
    for (; aa; aa = aa->Next) {
        if (aa->OperStatus != IfOperStatusUp) continue;
        for (PIP_ADAPTER_UNICAST_ADDRESS ua = aa->FirstUnicastAddress; ua; ua = ua->Next) {
            sockaddr_in* sa = (sockaddr_in*)ua->Address.lpSockaddr;
            char str[64];
            const char* p = inet_ntoa(sa->sin_addr);
            if (p) { snprintf(str, sizeof(str), "%s", p); out.push_back(str); }
        }
    }
    return out;
}

static DWORD WINAPI conn_thread_fn(LPVOID p) {
    SOCKET s = (SOCKET)(uintptr_t)p;
    connection_thread(s);
    return 0;
}

int server_run(const std::string& exeDir) {
    g_dataDir = exeDir + "\\data";
    g_serverName = "SChat";

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        printf("WSAStartup failed\n");
        return 1;
    }
    InitializeCriticalSection(&g_lock);

    if (!mkdirs(g_dataDir)) { printf("cannot create data directory\n"); return 1; }
    load_env();
    std::string cerr;
    if (!load_config(cerr)) { printf("config error: %s\n", cerr.c_str()); return 1; }
    if (!db_init(g_dataDir, cerr)) { printf("db init failed: %s\n", cerr.c_str()); return 1; }

    {
        std::string note =
            "=== SChat 使用说明 ===\n"
            "1. 打开浏览器访问 http://127.0.0.1:" + std::to_string(g_port) + "\n"
            "2. 局域网内其他电脑访问: http://<本机IP>:" + std::to_string(g_port) + "\n"
            "3. 服主(管理员): 昵称输入 admin, 密码为 data\\.env 中的 PASSWORD 值(默认 admins)。\n"
            "   管理员可删除任何人的公告; 普通用户只能修改/删除自己的公告。\n"
            "4. 数据目录 data/: 聊天记录(按天一个SQLite文件, 保留7天)、公告(不自动删除)、\n"
            "   文件(大文件保留5天, 图片保留7天)、setting.json(服务器名/端口)、.env(密码)。\n"
            "5. 修改服务器名或端口: 编辑 data\\setting.json 后重启。\n";
        write_file_all(g_dataDir + "\\说明.txt", note.data(), note.size());
    }

    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) { printf("socket failed\n"); return 1; }
    int reuse = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((u_short)g_port);
    if (bind(listener, (sockaddr*)&addr, sizeof(addr)) != 0) {
        printf("bind port %d failed (port in use or no permission?)\n", g_port);
        closesocket(listener);
        return 1;
    }
    if (listen(listener, 128) != 0) { printf("listen failed\n"); closesocket(listener); return 1; }
    g_listener = listener;

    db_sweep_chat(g_dataDir, kChatKeepDays);
    db_sweep_files(kImageKeepDays, kFileKeepDays);
    db_clean_tmp(g_dataDir, 86400);

    HANDLE kt = CreateThread(NULL, 0, keepalive_thread_fn, NULL, 0, NULL);
    HANDLE ct = CreateThread(NULL, 0, cleanup_thread_fn, NULL, 0, NULL);
    (void)kt; (void)ct;

    SetConsoleOutputCP(CP_UTF8);
    printf("============================================\n");
    printf("  SChat 聊天室服务器已启动\n");
    printf("  名称: %s\n", g_serverName.c_str());
    printf("  访问地址:\n");
    printf("    http://127.0.0.1:%d\n", g_port);
    for (const std::string& ip : local_ipv4s()) {
        if (ip != "127.0.0.1") printf("    http://%s:%d\n", ip.c_str(), g_port);
    }
    printf("  服主密码: %s (见 data\\.env)\n", g_adminPass.c_str());
    printf("  数据目录: %s\n", acp_to_utf8(g_dataDir).c_str());
    printf("============================================\n");
    fflush(stdout);

    HANDLE cin = CreateThread(NULL, 0, console_thread_fn, NULL, 0, NULL);
    (void)cin;

    for (;;) {
        SOCKET s = accept(listener, NULL, NULL);
        if (s == INVALID_SOCKET) {
            if (WSAGetLastError() == WSAEINTR || WSAGetLastError() == WSAENOTSOCK) break;
            continue;
        }
        DWORD tid = 0;
        HANDLE h = CreateThread(NULL, 1024 * 1024, conn_thread_fn, (LPVOID)(uintptr_t)s, 0, &tid);
        if (!h) {
            fprintf(stderr, "[conn] CreateThread failed err=%lu\n", GetLastError());
            fflush(stderr);
            closesocket(s);
        }
        else CloseHandle(h);
    }

    closesocket(listener);
    db_shutdown();
    WSACleanup();
    return 0;
}
