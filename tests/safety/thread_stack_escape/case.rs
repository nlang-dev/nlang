// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> thread_stack_escape -> Rust

fn launch() -> std::thread::JoinHandle<i32> {
    let value = 7;
    std::thread::spawn(|| value)
}
fn main() { std::hint::black_box(launch().join()); }
