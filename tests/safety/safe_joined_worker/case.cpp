// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> safe_joined_worker -> Cpp

#include <thread>
#include <cstdio>
int main() {
    int value = 7;
    std::thread worker([&] { std::printf("%d", value); });
    worker.join();
}
