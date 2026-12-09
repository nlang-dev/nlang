// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> shared_write_race -> Cpp

#include <thread>
int main() {
    int value = 0;
    std::thread first([&] { value = 1; });
    std::thread second([&] { value = 2; });
    first.join();
    second.join();
    return value;
}
