// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> double_free -> Cpp

#include <cstdlib>
int main() {
    auto data = static_cast<int*>(std::malloc(sizeof(int)));
    if (!data) return 0;
    auto alias = data;
    std::free(data);
    std::free(alias);
}
