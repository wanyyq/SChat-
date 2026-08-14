#pragma once
#include <string>
#include <vector>
#include <cstdint>

// Chat history retention (days): used by sweeps and history lookups alike
constexpr int kChatKeepDays = 7;

// Chat message record
struct MsgRec {
    int64_t id;
    std::string mid;
    std::string sender;
    std::string content; // JSON blocks array
    int64_t ts;
};

// File record
struct FileRec {
    int64_t id;
    std::string rel;       // files/YYYY-MM-DD/<rand>.<ext>
    std::string orig;      // original name
    int64_t size;
    std::string ext;
    std::string uploader;
    std::string kind;      // image | file
    int64_t ts;
};

// Announcement record
struct AnnRec {
    int64_t id;
    std::string author;
    std::string title;
    std::string content;
    int64_t ts;
};

// All use dataDir to build paths. Returns false on failure.

bool db_init(const std::string& dataDir, std::string& err);      // ensure dirs + schema, open ann/files dbs
void db_shutdown();

bool db_today_chat_path(const std::string& dataDir, std::string& out); // path of today's chat db

bool db_insert_message(const std::string& dataDir, const std::string& mid, const std::string& sender,
                       const std::string& content, int64_t ts, int64_t& outId);
bool db_recent_messages(const std::string& dataDir, int limit, std::vector<MsgRec>& out);

bool db_ann_list(std::vector<AnnRec>& out);
bool db_ann_insert(const std::string& author, const std::string& title, const std::string& content, int64_t ts, int64_t& outId);
bool db_ann_update(int64_t id, const std::string& title, const std::string& content);
bool db_ann_delete(int64_t id);
bool db_ann_get(int64_t id, AnnRec& out);

bool db_file_insert(const FileRec& f, int64_t& outId);
bool db_file_get(int64_t id, FileRec& out);
bool db_file_exists_path(const std::string& rel);
void db_file_delete(int64_t id);

// retention sweeps; returns number of removed rows (chat dbs deleted too)
int db_sweep_chat(const std::string& dataDir, int keepDays);
int db_sweep_files(int imageDays, int fileDays);
void db_clean_tmp(const std::string& dataDir, int maxAgeSec);
