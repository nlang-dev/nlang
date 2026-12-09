// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> helper_free -> Rust

fn release(data: Box<i32>) { drop(data); }
fn main() {
    let data = Box::new(7);
    release(data);
    std::hint::black_box(*data);
}
