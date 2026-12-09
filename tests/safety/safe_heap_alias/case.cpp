// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> safe_heap_alias -> Cpp

#include <cstdlib>
int main() {
    auto data = static_cast<int*>(std::malloc(sizeof(int)));
    if (!data) return 0;
    *data = 7;
    auto alias = data;
    int result = *alias;
    std::free(data);
    return result;
}
