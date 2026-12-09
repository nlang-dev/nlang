// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> reallocation_alias -> Rust

fn main() {
    let mut data = vec![7];
    let alias = &data[0];
    data.reserve(data.capacity() + 1);
    std::hint::black_box(*alias);
}
