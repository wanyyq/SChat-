#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <ctime>

std::string tolower_ascii(const std::string& s);
bool utf8_valid(const std::string& s);
std::string strip_controls(const std::string& s);   // remove C0/C1 control chars (keep \n)
std::string strip_all_controls(const std::string& s); // remove all control chars incl \n
std::string trim(const std::string& s);
bool hex_valid(const std::string& s);
std::string rand_hex(int nbytes);
std::string rand_alnum(int len);
std::string base64_encode(const unsigned char* d, size_t n);
bool sha1(const unsigned char* d, size_t n, unsigned char out[20]);
void rand_bytes(unsigned char* buf, size_t n);

std::string date_str(time_t t);       // YYYY-MM-DD (local)
std::string datetime_str(time_t t);   // YYYY-MM-DD HH:MM:SS (local)
int64_t now_ms();
int64_t now_s();

std::string url_decode(const std::string& s);
std::string url_encode(const std::string& s);
std::string lower_ext(const std::string& fname);          // "png"
bool ext_in_list(const std::string& fname, const std::vector<std::string>& exts);
std::string sanitize_header_filename(const std::string& s);
std::string fmt_size(uint64_t n);
bool file_exists(const std::string& p);
bool read_file_all(const std::string& p, std::vector<unsigned char>& out);
bool write_file_all(const std::string& p, const void* d, size_t n);
bool mkdirs(const std::string& p);
std::string content_type_for_ext(const std::string& ext);
int64_t parse_id(const std::string& s); // returns -1 if not positive int64
