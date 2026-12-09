// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> return_stack_address -> Rust

fn escape() -> &'static i32 {
    let value = 7;
    &value
}
fn main() { std::hint::black_box(*escape()); }
