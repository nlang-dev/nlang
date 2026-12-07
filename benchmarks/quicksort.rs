use std::time::Instant;

static mut DATA: Vec<u32> = Vec::new();
static mut SEED: u32 = 12345;

fn next_rand() -> u32 {
    unsafe {
        SEED = SEED.wrapping_mul(1664525).wrapping_add(1013904223);
        (SEED & 0x7fff_ffff) % 1_000_000
    }
}

fn qsort_n(data: &mut [u32], lo: isize, hi: isize) {
    if lo >= hi { return; }
    let pivot = data[hi as usize];
    let mut i = lo - 1;
    let mut j = lo;
    while j < hi {
        if data[j as usize] < pivot {
            i += 1;
            data.swap(i as usize, j as usize);
        }
        j += 1;
    }
    i += 1;
    data.swap(i as usize, hi as usize);
    qsort_n(data, lo, i - 1);
    qsort_n(data, i + 1, hi);
}

fn main() {
    let n: usize = std::env::args().nth(1).and_then(|s| s.parse().ok()).unwrap_or(1000);
    let mut data = vec![0u32; n];
    let t0 = Instant::now();
    for v in data.iter_mut() { *v = next_rand(); }
    let t1 = Instant::now();
    qsort_n(&mut data, 0, n as isize - 1);
    let t2 = Instant::now();
    let ok = data.windows(2).all(|w| w[0] <= w[1]);
    println!("Rust {} gen={} sort={} sorted={}", n,
             (t1 - t0).as_micros(), (t2 - t1).as_micros(), ok as i32);
}
