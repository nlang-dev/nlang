use std::time::Instant;

static mut SEED: u32 = 12345;

fn next_rand() -> u32 {
    unsafe {
        SEED = SEED.wrapping_mul(1664525).wrapping_add(1013904223);
        SEED & 0x7fff_ffff
    }
}

fn rand_unit() -> f64 {
    next_rand() as f64 / 2147483647.0
}

// exp by range reduction + Taylor series (kept local for a fair benchmark).
fn exp_approx(x: f64) -> f64 {
    if x < -700.0 { return 0.0; }
    if x > 700.0 { return 1.0e308; }
    let kf = x * 1.4426950408889634;
    let mut k = kf as i32;
    if (k as f64) > kf { k -= 1; }
    let r = x - (k as f64) * 0.6931471805599453;
    let mut term = 1.0;
    let mut sum = 1.0;
    for i in 1..=14 {
        term = term * r / (i as f64);
        sum += term;
    }
    let mut scale = 1.0;
    if k > 0 {
        for _ in 0..k { scale *= 2.0; }
    } else {
        for _ in 0..-k { scale *= 0.5; }
    }
    sum * scale
}

fn tanh_approx(t: f64) -> f64 {
    if t > 20.0 { return 1.0; }
    if t < -20.0 { return -1.0; }
    let e = exp_approx(2.0 * t);
    (e - 1.0) / (e + 1.0)
}

// "Special" activation: tanh-approximated GELU.
fn gelu(x: f64) -> f64 {
    let x3 = x * x * x;
    0.5 * x * (1.0 + tanh_approx(0.7978845608028654 * (x + 0.044715 * x3)))
}

fn fill_weights(w: &mut [f64]) {
    for v in w.iter_mut() { *v = rand_unit() * 0.002 - 0.001; }
}

fn activate(v: &mut [f64]) {
    for x in v.iter_mut() { *x = gelu(*x); }
}

fn matvec(w: &[f64], in_size: usize, out_size: usize, x: &[f64], y: &mut [f64]) {
    for j in 0..out_size {
        let mut acc = 0.0;
        for k in 0..in_size {
            acc = acc + w[j * in_size + k] * x[k];
        }
        y[j] = acc;
    }
}

fn main() {
    const IN: usize = 1024;
    const H1: usize = 4096;
    const H2: usize = 4096;
    const H3: usize = 2048;
    const OUT: usize = 1024;

    let t0 = Instant::now();
    let mut w1 = vec![0.0f64; IN * H1];
    let mut w2 = vec![0.0f64; H1 * H2];
    let mut w3 = vec![0.0f64; H2 * H3];
    let mut w4 = vec![0.0f64; H3 * OUT];
    fill_weights(&mut w1);
    fill_weights(&mut w2);
    fill_weights(&mut w3);
    fill_weights(&mut w4);
    let t1 = Instant::now();

    let mut x = vec![0.0f64; IN];
    let mut h1 = vec![0.0f64; H1];
    let mut h2 = vec![0.0f64; H2];
    let mut h3 = vec![0.0f64; H3];
    let mut y = vec![0.0f64; OUT];
    for i in 0..IN { x[i] = rand_unit() * 2.0 - 1.0; }

    let mut total = 0.0f64;
    let t2 = Instant::now();
    for _ in 0..5 {
        matvec(&w1, IN, H1, &x, &mut h1); activate(&mut h1);
        matvec(&w2, H1, H2, &h1, &mut h2); activate(&mut h2);
        matvec(&w3, H2, H3, &h2, &mut h3); activate(&mut h3);
        matvec(&w4, H3, OUT, &h3, &mut y);
        for i in 0..OUT {
            total += y[i];
            if y[i] < 0.0 { total -= 2.0 * y[i]; }
        }
    }
    let t3 = Instant::now();

    println!("Rust 30M gen={} fwd={} chk={}", (t1 - t0).as_micros(), (t3 - t2).as_micros(),
             (total * 1000000.0) as i32);
}
