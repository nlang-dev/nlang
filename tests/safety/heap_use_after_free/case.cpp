// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> heap_use_after_free -> Cpp

#include <cstdlib>
int main() {
    auto data = static_cast<int*>(std::malloc(sizeof(int)));
    if (!data) return 0;
    *data = 7;
    auto alias = data;
    std::free(data);
    return *alias;
}
