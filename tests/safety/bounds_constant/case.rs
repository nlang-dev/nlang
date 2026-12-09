// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> bounds_constant -> Rust

fn main() {
    let data = [1, 2, 3, 4];
    std::hint::black_box(data[4]);
}
