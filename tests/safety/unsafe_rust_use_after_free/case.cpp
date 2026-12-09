// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> unsafe_rust_use_after_free -> Cpp

#include <cstdlib>
int main() {
    auto data = static_cast<int*>(std::malloc(sizeof(int)));
    if (!data) return 0;
    *data = 7;
    std::free(data);
    return *data;
}
