import sys, time

n = int(sys.argv[1]) if len(sys.argv) > 1 else 1000
seed = 12345
data = [0] * n

def next_rand():
    global seed
    seed = (seed * 1664525 + 1013904223) & 0xFFFFFFFF
    return (seed & 0x7FFFFFFF) % 1000000

sys.setrecursionlimit(max(10000, n + 10))

def qsort(lo, hi):
    if lo >= hi:
        return
    pivot = data[hi]
    i = lo - 1
    for j in range(lo, hi):
        if data[j] < pivot:
            i += 1
            data[i], data[j] = data[j], data[i]
    i += 1
    data[i], data[hi] = data[hi], data[i]
    qsort(lo, i - 1)
    qsort(i + 1, hi)

t0 = time.perf_counter()
for i in range(n):
    data[i] = next_rand()
t1 = time.perf_counter()
qsort(0, n - 1)
t2 = time.perf_counter()
ok = all(data[i - 1] <= data[i] for i in range(1, n))
print(f"Python {n} gen={int((t1-t0)*1000)} sort={int((t2-t1)*1000)} sorted={int(ok)}")
