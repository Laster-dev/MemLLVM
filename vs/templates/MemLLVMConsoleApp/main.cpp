#include <windows.h>
#include <cstdio>
#include <vector>
#include <string>

int main() {
    std::vector<std::string> parts = { "Hello", "from", "MemLLVM", "C++20!" };
    for (size_t i = 0; i < parts.size(); ++i) {
        std::printf("%s%s", parts[i].c_str(), (i + 1 < parts.size()) ? " " : "\n");
    }
    return 0;
}
