#pragma once
#include <string>
#include <vector>
#include <utility>
#include <cstdint>

enum class JType { Null, Bool, Int, Double, Str, Arr, Obj };

struct Json {
    JType t = JType::Null;
    bool b = false;
    int64_t i = 0;
    double f = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    static Json obj() { Json j; j.t = JType::Obj; return j; }
    static Json arr() { Json j; j.t = JType::Arr; return j; }
    static Json str(const std::string& v) { Json j; j.t = JType::Str; j.s = v; return j; }
    static Json integer(int64_t v) { Json j; j.t = JType::Int; j.i = v; return j; }
    static Json boolean(bool v) { Json j; j.t = JType::Bool; j.b = v; return j; }

    bool is_obj() const { return t == JType::Obj; }
    bool is_arr() const { return t == JType::Arr; }
    bool is_str() const { return t == JType::Str; }
    bool is_int() const { return t == JType::Int; }

    void put(const std::string& k, const Json& v) { o.emplace_back(k, v); }
    void push(const Json& v) { a.push_back(v); }

    const Json* get(const std::string& k) const {
        if (t != JType::Obj) return nullptr;
        for (const auto& kv : o) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    Json* get(const std::string& k) {
        if (t != JType::Obj) return nullptr;
        for (auto& kv : o) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    std::string str_val() const { return t == JType::Str ? s : std::string(); }
    int64_t int_val() const { return t == JType::Int ? i : 0; }
    bool bool_val() const { return t == JType::Bool && b; }
};

// Limits: depth <= 16, container items <= 1024, string <= 1MB. Returns Null on failure.
Json json_parse(const std::string& s, bool* ok = nullptr);
std::string json_dump(const Json& j);
