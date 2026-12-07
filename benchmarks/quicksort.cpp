#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

static std::vector<uint32_t> data;
static uint32_t seed = 12345;

static uint32_t nextRand() {
    seed = seed * 1664525u + 1013904223u;
    return (seed & 0x7fffffffu) % 1000000u;
}

static void qsortN(int lo, int hi) {
    if (lo >= hi) return;
    uint32_t pivot = data[hi];
    int i = lo - 1;
    for (int j = lo; j < hi; ++j) {
        if (data[j] < pivot) {
            ++i;
            uint32_t tmp = data[i]; data[i] = data[j]; data[j] = tmp;
        }
    }
    ++i;
    uint32_t tmp = data[i]; data[i] = data[hi]; data[hi] = tmp;
    qsortN(lo, i - 1);
    qsortN(i + 1, hi);
}

int main(int argc, char** argv) {
    int n = argc > 1 ? std::atoi(argv[1]) : 1000;
    data.resize(static_cast<size_t>(n));
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) data[static_cast<size_t>(i)] = nextRand();
    auto t1 = std::chrono::steady_clock::now();
    qsortN(0, n - 1);
    auto t2 = std::chrono::steady_clock::now();
    int ok = 1;
    for (int i = 1; i < n; ++i) if (data[i - 1] > data[i]) ok = 0;
    auto ms = [](auto a, auto b) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
    };
    std::printf("C++ %d gen=%lld sort=%lld sorted=%d\n", n,
                (long long)ms(t0, t1), (long long)ms(t1, t2), ok);
    return 0;
}
