// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> thread_free_while_live -> Rust

fn main() {
    let data = Box::new(7);
    std::thread::scope(|scope| {
        scope.spawn(|| std::hint::black_box(*data));
        drop(data);
    });
}
