// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> helper_free -> Cpp

#include <cstdlib>
void release(int* data) { std::free(data); }
int main() {
    auto data = static_cast<int*>(std::malloc(sizeof(int)));
    if (!data) return 0;
    *data = 7;
    release(data);
    return *data;
}
