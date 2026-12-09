// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> heap_use_after_free -> Rust

fn main() {
    let data = Box::new(7);
    let alias = &*data;
    drop(data);
    std::hint::black_box(*alias);
}
