// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> dynamic_bounds -> Rust

fn main() {
    let data = [1, 2, 3, 4];
    let index = std::hint::black_box(4_usize);
    std::hint::black_box(data[index]);
}
