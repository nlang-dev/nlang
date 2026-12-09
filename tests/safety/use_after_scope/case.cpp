// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> use_after_scope -> Cpp

int main() {
    int* pointer;
    {
        int value = 7;
        pointer = &value;
    }
    return *pointer;
}
