// Resource embedder: converts files ("url=path" args) into res.cpp/res.h byte arrays.
// usage: embed <out.cpp> <out.h> url=path [url=path ...]
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <sys/stat.h>

static void mkdirs(const char* p) {
    std::string s = p;
    size_t pos = 0;
    while ((pos = s.find_first_of("/\\", pos)) != std::string::npos) {
        std::string part = s.substr(0, pos);
        if (!part.empty()) mkdir(part.c_str());
        pos++;
    }
}

static bool read_file(const std::string& path, std::vector<unsigned char>& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return false; }
    out.resize((size_t)sz);
    size_t rd = sz > 0 ? fread(out.data(), 1, (size_t)sz, f) : 0;
    fclose(f);
    return rd == (size_t)sz;
}

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: embed <out.cpp> <out.h> url=path ...\n");
        return 1;
    }
    std::string cpp = argv[1];
    std::string hdr = argv[2];
    mkdirs(cpp.c_str());
    mkdirs(hdr.c_str());

    FILE* c = fopen(cpp.c_str(), "w");
    FILE* h = fopen(hdr.c_str(), "w");
    if (!c || !h) { fprintf(stderr, "cannot open outputs\n"); return 1; }

    fprintf(h, "#pragma once\n#include <cstdint>\nstruct EmbedRes { const char* url; const unsigned char* data; unsigned int len; };\nextern const EmbedRes g_res[];\nextern const int g_res_count;\n");
    fprintf(c, "#include \"res.h\"\n");

    int count = 0;
    for (int i = 3; i < argc; i++) {
        std::string arg = argv[i];
        size_t eq = arg.find('=');
        if (eq == std::string::npos) continue;
        std::string url = arg.substr(0, eq);
        std::string path = arg.substr(eq + 1);
        std::vector<unsigned char> data;
        if (!read_file(path, data)) {
            fprintf(stderr, "cannot read %s\n", path.c_str());
            return 1;
        }
        std::string sym = "res_";
        for (char ch : url) {
            if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_') sym += ch;
            else if (ch >= 'A' && ch <= 'Z') sym += (char)(ch + 32);
            else sym += '_';
        }
        fprintf(c, "static const unsigned char %s[] = {\n", sym.c_str());
        for (size_t k = 0; k < data.size(); k++) {
            fprintf(c, "0x%02x,", data[k]);
            if ((k & 31) == 31) fprintf(c, "\n");
        }
        fprintf(c, "\n};\n");
        fprintf(c, "static const EmbedRes r%d = { \"%s\", %s, %u };\n", count, url.c_str(), sym.c_str(), (unsigned)data.size());
        count++;
    }
    fprintf(c, "const EmbedRes g_res[] = {");
    for (int i = 0; i < count; i++) {
        if (i) fprintf(c, ",");
        fprintf(c, "r%d", i);
    }
    fprintf(c, "};\nconst int g_res_count = %d;\n", count);
    fclose(c);
    fclose(h);
    return 0;
}
