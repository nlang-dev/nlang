// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> unsafe_rust_use_after_free -> Rust

fn main() {
    let data = Box::into_raw(Box::new(7));
    unsafe {
        drop(Box::from_raw(data));
        std::hint::black_box(*data);
    }
}
