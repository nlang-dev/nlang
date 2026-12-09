// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> shared_write_race -> Rust

fn main() {
    let mut value = 0;
    std::thread::scope(|scope| {
        scope.spawn(|| value = 1);
        scope.spawn(|| value = 2);
    });
    std::hint::black_box(value);
}
