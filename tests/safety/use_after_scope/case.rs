// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> use_after_scope -> Rust

fn main() {
    let pointer;
    {
        let value = 7;
        pointer = &value;
    }
    std::hint::black_box(*pointer);
}
