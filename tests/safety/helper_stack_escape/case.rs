// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> helper_stack_escape -> Rust

fn identity(data: &i32) -> &i32 { data }
fn escape() -> &'static i32 {
    let value = 7;
    identity(&value)
}
fn main() { std::hint::black_box(*escape()); }
