// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> safe_scope -> Rust

fn main() {
    let value = 7;
    let pointer = &value;
    std::hint::black_box(*pointer);
}
