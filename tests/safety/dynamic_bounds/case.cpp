// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> dynamic_bounds -> Cpp

int opaque(int value) { return value; }
int main() {
    int data[4] = {1, 2, 3, 4};
    return data[opaque(4)];
}
