#include "db.h"
#include "util.h"

#include <sqlite3.h>
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <algorithm>

static sqlite3* g_ann = NULL;
static sqlite3* g_files = NULL;
static std::string g_dataDir;

// sqlite3_open expects UTF-8 paths; our paths are ACP-encoded (exeDir from GetModuleFileNameA).
// Convert ACP -> UTF-16 and use open16 so Chinese paths work on any codepage.
static int open_db(const std::string& pathA, sqlite3** db) {
    int wlen = MultiByteToWideChar(CP_ACP, 0, pathA.c_str(), -1, NULL, 0);
    if (wlen <= 0) return SQLITE_CANTOPEN;
    std::vector<wchar_t> wpath((size_t)wlen);
    MultiByteToWideChar(CP_ACP, 0, pathA.c_str(), -1, wpath.data(), wlen);
    return sqlite3_open16(wpath.data(), db);
}

static bool sql_ok(int rc, sqlite3* db, const char* what) {
    if (rc == SQLITE_OK || rc == SQLITE_DONE || rc == SQLITE_ROW) return true;
    return false;
}

static bool exec(sqlite3* db, const char* sql) {
    char* err = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        sqlite3_free(err);
        return false;
    }
    return true;
}

static sqlite3_stmt* prep(sqlite3* db, const char* sql) {
    sqlite3_stmt* st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return NULL;
    return st;
}

bool db_init(const std::string& dataDir, std::string& err) {
    g_dataDir = dataDir;
    if (!mkdirs(dataDir + "\\chat")) { err = "cannot create data\\chat"; return false; }
    if (!mkdirs(dataDir + "\\files")) { err = "cannot create data\\files"; return false; }
    if (!mkdirs(dataDir + "\\tmp")) { err = "cannot create data\\tmp"; return false; }

    if (open_db(dataDir + "\\announcements.db", &g_ann) != SQLITE_OK) {
        err = "cannot open announcements.db";
        return false;
    }
    sqlite3_busy_timeout(g_ann, 5000);
    if (!exec(g_ann, "PRAGMA journal_mode=WAL;")) { err = "ann pragma"; return false; }
    if (!exec(g_ann, "CREATE TABLE IF NOT EXISTS announcements(id INTEGER PRIMARY KEY AUTOINCREMENT,"
                     " author TEXT NOT NULL, title TEXT NOT NULL, content TEXT NOT NULL, ts INTEGER NOT NULL);")) {
        err = "ann schema";
        return false;
    }

    if (open_db(dataDir + "\\files.db", &g_files) != SQLITE_OK) {
        err = "cannot open files.db";
        return false;
    }
    sqlite3_busy_timeout(g_files, 5000);
    if (!exec(g_files, "PRAGMA journal_mode=WAL;")) { err = "files pragma"; return false; }
    if (!exec(g_files, "CREATE TABLE IF NOT EXISTS files(id INTEGER PRIMARY KEY AUTOINCREMENT,"
                       " rel TEXT NOT NULL UNIQUE, orig TEXT NOT NULL, size INTEGER NOT NULL,"
                       " ext TEXT NOT NULL, uploader TEXT NOT NULL, kind TEXT NOT NULL, ts INTEGER NOT NULL);")) {
        err = "files schema";
        return false;
    }
    return true;
}

void db_shutdown() {
    if (g_ann) sqlite3_close(g_ann);
    if (g_files) sqlite3_close(g_files);
    g_ann = g_files = NULL;
}

bool db_today_chat_path(const std::string& dataDir, std::string& out) {
    out = dataDir + "\\chat\\" + date_str(now_s()) + ".db";
    return true;
}

static bool open_chat_file(const std::string& path, sqlite3** db) {
    if (open_db(path, db) != SQLITE_OK) return false;
    sqlite3_busy_timeout(*db, 5000);
    if (!exec(*db, "CREATE TABLE IF NOT EXISTS messages(id INTEGER PRIMARY KEY AUTOINCREMENT,"
                   " mid TEXT NOT NULL UNIQUE, sender TEXT NOT NULL, content TEXT NOT NULL, ts INTEGER NOT NULL);")) {
        sqlite3_close(*db);
        *db = NULL;
        return false;
    }
    return true;
}

static bool open_chat(const std::string& dataDir, sqlite3** db) {
    std::string path;
    db_today_chat_path(dataDir, path);
    return open_chat_file(path, db);
}

bool db_insert_message(const std::string& dataDir, const std::string& mid, const std::string& sender,
                       const std::string& content, int64_t ts, int64_t& outId) {
    sqlite3* db = NULL;
    if (!open_chat(dataDir, &db)) return false;
    sqlite3_stmt* st = prep(db, "INSERT INTO messages(mid, sender, content, ts) VALUES(?1,?2,?3,?4);");
    bool ok = false;
    if (st) {
        sqlite3_bind_text(st, 1, mid.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, sender.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 3, content.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(st, 4, (sqlite3_int64)ts);
        ok = sql_ok(sqlite3_step(st), db, "insert");
        if (ok) outId = sqlite3_last_insert_rowid(db);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return ok;
}

bool db_recent_messages(const std::string& dataDir, int limit, std::vector<MsgRec>& out) {
    // Walk back from today through the retention window so that messages from
    // previous days (still stored on disk) are visible after a new day begins.
    std::vector<MsgRec> all;
    int64_t now = now_s();
    for (int back = 0; back < kChatKeepDays && (int)all.size() < limit; back++) {
        std::string path = dataDir + "\\chat\\" + date_str(now - (int64_t)back * 86400) + ".db";
        if (!file_exists(path)) continue;
        sqlite3* db = NULL;
        if (!open_chat_file(path, &db)) continue;
        int need = limit - (int)all.size();
        sqlite3_stmt* st = prep(db, "SELECT id, mid, sender, content, ts FROM messages ORDER BY id DESC LIMIT ?1;");
        if (st) {
            sqlite3_bind_int(st, 1, need);
            while (sqlite3_step(st) == SQLITE_ROW) {
                MsgRec m;
                m.id = (int64_t)sqlite3_column_int64(st, 0);
                m.mid = (const char*)sqlite3_column_text(st, 1);
                m.sender = (const char*)sqlite3_column_text(st, 2);
                m.content = (const char*)sqlite3_column_text(st, 3);
                m.ts = (int64_t)sqlite3_column_int64(st, 4);
                all.push_back(m);
            }
            sqlite3_finalize(st);
        }
        sqlite3_close(db);
    }
    std::sort(all.begin(), all.end(), [](const MsgRec& a, const MsgRec& b) {
        if (a.ts != b.ts) return a.ts < b.ts;
        return a.id < b.id;
    });
    out = all;
    return true;
}

bool db_ann_list(std::vector<AnnRec>& out) {
    sqlite3_stmt* st = prep(g_ann, "SELECT id, author, title, content, ts FROM announcements ORDER BY id DESC;");
    if (!st) return false;
    while (sqlite3_step(st) == SQLITE_ROW) {
        AnnRec a;
        a.id = (int64_t)sqlite3_column_int64(st, 0);
        a.author = (const char*)sqlite3_column_text(st, 1);
        a.title = (const char*)sqlite3_column_text(st, 2);
        a.content = (const char*)sqlite3_column_text(st, 3);
        a.ts = (int64_t)sqlite3_column_int64(st, 4);
        out.push_back(a);
    }
    sqlite3_finalize(st);
    return true;
}

bool db_ann_insert(const std::string& author, const std::string& title, const std::string& content,
                   int64_t ts, int64_t& outId) {
    sqlite3_stmt* st = prep(g_ann, "INSERT INTO announcements(author, title, content, ts) VALUES(?1,?2,?3,?4);");
    if (!st) return false;
    sqlite3_bind_text(st, 1, author.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, content.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 4, (sqlite3_int64)ts);
    bool ok = sql_ok(sqlite3_step(st), g_ann, "ann insert");
    if (ok) outId = sqlite3_last_insert_rowid(g_ann);
    sqlite3_finalize(st);
    return ok;
}

bool db_ann_update(int64_t id, const std::string& title, const std::string& content) {
    sqlite3_stmt* st = prep(g_ann, "UPDATE announcements SET title=?1, content=?2 WHERE id=?3;");
    if (!st) return false;
    sqlite3_bind_text(st, 1, title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, content.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, (sqlite3_int64)id);
    bool ok = sql_ok(sqlite3_step(st), g_ann, "ann update");
    sqlite3_finalize(st);
    return ok;
}

bool db_ann_delete(int64_t id) {
    sqlite3_stmt* st = prep(g_ann, "DELETE FROM announcements WHERE id=?1;");
    if (!st) return false;
    sqlite3_bind_int64(st, 1, (sqlite3_int64)id);
    bool ok = sql_ok(sqlite3_step(st), g_ann, "ann delete");
    sqlite3_finalize(st);
    return ok;
}

bool db_ann_get(int64_t id, AnnRec& out) {
    sqlite3_stmt* st = prep(g_ann, "SELECT id, author, title, content, ts FROM announcements WHERE id=?1;");
    if (!st) return false;
    sqlite3_bind_int64(st, 1, (sqlite3_int64)id);
    bool ok = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out.id = (int64_t)sqlite3_column_int64(st, 0);
        out.author = (const char*)sqlite3_column_text(st, 1);
        out.title = (const char*)sqlite3_column_text(st, 2);
        out.content = (const char*)sqlite3_column_text(st, 3);
        out.ts = (int64_t)sqlite3_column_int64(st, 4);
        ok = true;
    }
    sqlite3_finalize(st);
    return ok;
}

bool db_file_insert(const FileRec& f, int64_t& outId) {
    sqlite3_stmt* st = prep(g_files, "INSERT INTO files(rel, orig, size, ext, uploader, kind, ts) VALUES(?1,?2,?3,?4,?5,?6,?7);");
    if (!st) return false;
    sqlite3_bind_text(st, 1, f.rel.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, f.orig.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, (sqlite3_int64)f.size);
    sqlite3_bind_text(st, 4, f.ext.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, f.uploader.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 6, f.kind.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 7, (sqlite3_int64)f.ts);
    bool ok = sql_ok(sqlite3_step(st), g_files, "file insert");
    if (ok) outId = sqlite3_last_insert_rowid(g_files);
    sqlite3_finalize(st);
    return ok;
}

bool db_file_get(int64_t id, FileRec& out) {
    sqlite3_stmt* st = prep(g_files, "SELECT id, rel, orig, size, ext, uploader, kind, ts FROM files WHERE id=?1;");
    if (!st) return false;
    sqlite3_bind_int64(st, 1, (sqlite3_int64)id);
    bool ok = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out.id = (int64_t)sqlite3_column_int64(st, 0);
        out.rel = (const char*)sqlite3_column_text(st, 1);
        out.orig = (const char*)sqlite3_column_text(st, 2);
        out.size = (int64_t)sqlite3_column_int64(st, 3);
        out.ext = (const char*)sqlite3_column_text(st, 4);
        out.uploader = (const char*)sqlite3_column_text(st, 5);
        out.kind = (const char*)sqlite3_column_text(st, 6);
        out.ts = (int64_t)sqlite3_column_int64(st, 7);
        ok = true;
    }
    sqlite3_finalize(st);
    return ok;
}

void db_file_delete(int64_t id) {
    sqlite3_stmt* st = prep(g_files, "DELETE FROM files WHERE id=?1;");
    if (st) {
        sqlite3_bind_int64(st, 1, (sqlite3_int64)id);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
}

int db_sweep_chat(const std::string& dataDir, int keepDays) {
    int64_t cutoff = now_s() - (int64_t)keepDays * 86400;
    std::string dir = dataDir + "\\chat";
    std::string pat = dir + "\\*.db";
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat.c_str(), &fd);
    int removed = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::string name = fd.cFileName;
            // "YYYY-MM-DD.db" -> 13 chars, date prefix at [0,10)
            if (name.size() == 13 && name[4] == '-' && name[7] == '-') {
                time_t t = 0;
                struct tm tmv;
                memset(&tmv, 0, sizeof(tmv));
                tmv.tm_year = atoi(name.substr(0, 4).c_str()) - 1900;
                tmv.tm_mon = atoi(name.substr(5, 2).c_str()) - 1;
                tmv.tm_mday = atoi(name.substr(8, 2).c_str());
                t = mktime(&tmv);
                if (t > 0 && t < cutoff) {
                    DeleteFileA((dir + "\\" + name).c_str());
                    removed++;
                }
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    return removed;
}

int db_sweep_files(int imageDays, int fileDays) {
    int64_t now = now_s();
    sqlite3_stmt* st = prep(g_files, "SELECT id, rel, kind, ts FROM files;");
    if (!st) return 0;
    int removed = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        int64_t id = (int64_t)sqlite3_column_int64(st, 0);
        const char* rel = (const char*)sqlite3_column_text(st, 1);
        const char* kind = (const char*)sqlite3_column_text(st, 2);
        int64_t ts = (int64_t)sqlite3_column_int64(st, 3);
        int days = (kind && strcmp(kind, "image") == 0) ? imageDays : fileDays;
        if (now - ts > (int64_t)days * 86400) {
            std::string p = g_dataDir + "\\" + (rel ? rel : "");
            if (!p.empty()) DeleteFileA(p.c_str());
            db_file_delete(id);
            removed++;
        }
    }
    sqlite3_finalize(st);
    return removed;
}

void db_clean_tmp(const std::string& dataDir, int maxAgeSec) {
    std::string dir = dataDir + "\\tmp";
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*.part").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::string full = dir + "\\" + fd.cFileName;
            FILETIME ft;
            HANDLE fh = CreateFileA(full.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
            if (fh != INVALID_HANDLE_VALUE) {
                if (GetFileTime(fh, &ft, NULL, NULL)) {
                    FILETIME nowf;
                    GetSystemTimeAsFileTime(&nowf);
                    ULARGE_INTEGER a, b;
                    a.LowPart = ft.dwLowDateTime; a.HighPart = ft.dwHighDateTime;
                    b.LowPart = nowf.dwLowDateTime; b.HighPart = nowf.dwHighDateTime;
                    if ((b.QuadPart - a.QuadPart) / 10000000ULL > (unsigned long long)maxAgeSec) {
                        CloseHandle(fh);
                        DeleteFileA(full.c_str());
                        continue;
                    }
                }
                CloseHandle(fh);
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
}
