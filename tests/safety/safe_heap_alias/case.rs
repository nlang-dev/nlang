// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> safe_heap_alias -> Rust

fn main() {
    let data = Box::new(7);
    let alias = &*data;
    std::hint::black_box(*alias);
    drop(data);
}
