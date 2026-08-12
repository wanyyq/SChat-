#include "app.h"
#include <windows.h>
#include <cstdio>
#include <string>

int main() {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    SetConsoleTitleA("SChat Server");
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        printf("cannot resolve executable path\n");
        return 1;
    }
    std::string exeDir = buf;
    size_t p = exeDir.find_last_of("\\/");
    if (p != std::string::npos) exeDir = exeDir.substr(0, p);
    return server_run(exeDir);
}
