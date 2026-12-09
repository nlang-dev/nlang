// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> reallocation_alias -> Cpp

#include <vector>
int main() {
    std::vector<int> data{7};
    int& alias = data[0];
    data.reserve(data.capacity() + 1);
    return alias;
}
