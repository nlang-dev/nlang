// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> double_free -> Rust

fn main() {
    let data = Box::new(7);
    drop(data);
    drop(data);
}
