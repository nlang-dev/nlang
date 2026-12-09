// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> safe_joined_worker -> Rust

fn main() {
    let value = 7;
    std::thread::scope(|scope| {
        scope.spawn(|| std::hint::black_box(value));
    });
}
