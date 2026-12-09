// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> return_stack_address -> Cpp

int* escape() {
    int value = 7;
    return &value;
}
int main() { return *escape(); }
