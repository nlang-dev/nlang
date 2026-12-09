// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> global_stack_escape -> Cpp

int* saved;
void remember() {
    int value = 7;
    saved = &value;
}
int main() { remember(); return *saved; }
