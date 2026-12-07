#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

static uint32_t seed = 12345;

static uint32_t nextRand() {
    seed = seed * 1664525u + 1013904223u;
    return seed & 0x7fffffffu;
}

static double randUnit() {
    return static_cast<double>(nextRand()) / 2147483647.0;
}

// exp by range reduction + Taylor series (kept local for a fair benchmark).
static double expApprox(double x) {
    if (x < -700.0) return 0.0;
    if (x > 700.0) return 1.0e308;
    double kf = x * 1.4426950408889634;
    int k = static_cast<int>(kf);
    if (static_cast<double>(k) > kf) k -= 1;
    double r = x - static_cast<double>(k) * 0.6931471805599453;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i <= 14; ++i) {
        term = term * r / static_cast<double>(i);
        sum += term;
    }
    double scale = 1.0;
    if (k > 0) { for (int j = 0; j < k; ++j) scale *= 2.0; }
    else { for (int j = 0; j < -k; ++j) scale *= 0.5; }
    return sum * scale;
}

static double tanhApprox(double t) {
    if (t > 20.0) return 1.0;
    if (t < -20.0) return -1.0;
    double e = expApprox(2.0 * t);
    return (e - 1.0) / (e + 1.0);
}

// "Special" activation: tanh-approximated GELU.
static double gelu(double x) {
    double x3 = x * x * x;
    return 0.5 * x * (1.0 + tanhApprox(0.7978845608028654 * (x + 0.044715 * x3)));
}

static void fillWeights(std::vector<double>& w) {
    for (size_t i = 0; i < w.size(); ++i) w[i] = randUnit() * 0.002 - 0.001;
}

static void activate(std::vector<double>& v) {
    for (size_t i = 0; i < v.size(); ++i) v[i] = gelu(v[i]);
}

static void matvec(const std::vector<double>& w, int inSize, int outSize,
                   const std::vector<double>& x, std::vector<double>& y) {
    for (int j = 0; j < outSize; ++j) {
        double acc = 0.0;
        for (int k = 0; k < inSize; ++k) acc = acc + w[static_cast<size_t>(j) * inSize + k] * x[k];
        y[j] = acc;
    }
}

int main() {
    const int IN = 1024, H1 = 4096, H2 = 4096, H3 = 2048, OUT = 1024;
    auto t0 = std::chrono::steady_clock::now();
    std::vector<double> w1((size_t)IN * H1), w2((size_t)H1 * H2), w3((size_t)H2 * H3), w4((size_t)H3 * OUT);
    fillWeights(w1); fillWeights(w2); fillWeights(w3); fillWeights(w4);
    auto t1 = std::chrono::steady_clock::now();

    std::vector<double> x(IN), h1(H1), h2(H2), h3(H3), y(OUT);
    for (int i = 0; i < IN; ++i) x[i] = randUnit() * 2.0 - 1.0;

    double total = 0.0;
    auto t2 = std::chrono::steady_clock::now();
    for (int pass = 0; pass < 5; ++pass) {
        matvec(w1, IN, H1, x, h1); activate(h1);
        matvec(w2, H1, H2, h1, h2); activate(h2);
        matvec(w3, H2, H3, h2, h3); activate(h3);
        matvec(w4, H3, OUT, h3, y);
        for (int i = 0; i < OUT; ++i) {
            total += y[i];
            if (y[i] < 0.0) total -= 2.0 * y[i];
        }
    }
    auto t3 = std::chrono::steady_clock::now();
    auto us = [](auto a, auto b) {
        return (long long)std::chrono::duration_cast<std::chrono::microseconds>(b - a).count();
    };
    std::printf("C++ 30M gen=%lld fwd=%lld chk=%d\n", us(t0, t1), us(t2, t3),
                (int)(total * 1000000.0));
    return 0;
}
