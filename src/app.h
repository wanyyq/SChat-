#pragma once
#include <string>

// Runs the server until fatal error; returns process exit code.
int server_run(const std::string& exeDir);
