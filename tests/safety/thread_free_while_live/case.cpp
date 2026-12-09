// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> thread_free_while_live -> Cpp

#include <atomic>
#include <cstdlib>
#include <thread>
#include <cstdio>
int main() {
    auto data = static_cast<int*>(std::malloc(sizeof(int)));
    if (!data) return 0;
    *data = 7;
    std::atomic<bool> ready{false};
    std::thread worker([&] {
        while (!ready.load(std::memory_order_acquire)) {}
        std::printf("%d", *data);
    });
    std::free(data);
    ready.store(true, std::memory_order_release);
    worker.join();
}
