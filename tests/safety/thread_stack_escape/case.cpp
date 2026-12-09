// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> thread_stack_escape -> Cpp

#include <atomic>
#include <thread>
#include <cstdio>
std::thread launch(std::atomic<bool>& ready) {
    int value = 7;
    return std::thread([&] {
        while (!ready.load(std::memory_order_acquire)) {}
        std::printf("%d", value);
    });
}
int main() {
    std::atomic<bool> ready{false};
    auto worker = launch(ready);
    ready.store(true, std::memory_order_release);
    worker.join();
}
