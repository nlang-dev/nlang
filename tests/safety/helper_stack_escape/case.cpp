// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> helper_stack_escape -> Cpp

int* identity(int* data) { return data; }
int* escape() {
    int value = 7;
    return identity(&value);
}
int main() { return *escape(); }
