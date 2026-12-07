const n = parseInt(process.argv[2] || "1000", 10);
let seed = 12345 >>> 0;
function nextRand() {
    seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
    return ((seed & 0x7fffffff) % 1000000) >>> 0;
}
const data = new Uint32Array(n);
function qsort(lo, hi) {
    if (lo >= hi) return;
    const pivot = data[hi];
    let i = lo - 1;
    for (let j = lo; j < hi; j++) {
        if (data[j] < pivot) {
            i++;
            const t = data[i]; data[i] = data[j]; data[j] = t;
        }
    }
    i++;
    const t = data[i]; data[i] = data[hi]; data[hi] = t;
    qsort(lo, i - 1);
    qsort(i + 1, hi);
}
const t0 = performance.now();
for (let i = 0; i < n; i++) data[i] = nextRand();
const t1 = performance.now();
qsort(0, n - 1);
const t2 = performance.now();
let ok = 1;
for (let i = 1; i < n; i++) if (data[i - 1] > data[i]) ok = 0;
console.log(`JS ${n} gen=${Math.round(t1 - t0)} sort=${Math.round(t2 - t1)} sorted=${ok}`);
