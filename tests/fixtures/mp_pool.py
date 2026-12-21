import multiprocessing as mp
import sys
import time


def work(n):
    print(f"worker {n}", flush=True)
    sq = n * n
    return sq


if __name__ == "__main__":
    mp.set_start_method(sys.argv[1] if len(sys.argv) > 1 else "spawn")
    time.sleep(float(sys.argv[2]) if len(sys.argv) > 2 else 0)
    with mp.Pool(2) as pool:
        print("results", pool.map(work, [1, 2, 3]), flush=True)
    print("parent done", flush=True)
