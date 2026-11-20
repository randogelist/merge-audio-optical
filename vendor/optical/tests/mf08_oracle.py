"""Run with Python 3 on a host with a C11 compiler, e.g. python3 tests/mf08_oracle.py.

CC can name clang, gcc or another compiler that supports GNU-style flags.
The shared test library is built in a temporary directory.
"""
import cmath
import ctypes as ct
import math
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile


class Bank(ct.Structure):
    _fields_ = [(field, ct.c_double) for field in
                ("strength", "w", "a", "pair_re", "pair_im", "channel_rel", "norm_rel",
                 "plus_rel", "minus_rel")]


class Result(ct.Structure):
    _fields_ = [("kind", ct.c_int), ("steps", ct.c_uint)]


def model_oracle():
    pi = math.pi
    k, ell, K, Kprime = [2*pi*i for i in (1, 2, 3, 4)]
    sp = 3084916/1348695 - 1j * 159356/1787805
    sm = 72031/82719 - 1j * 38959/582855
    D = -2 * K * Kprime * (k-ell) / (4j)
    L = [D / (-1j * s / (8*pi)) for s in (sp, sm)]
    strength = sum(abs(v)**2 for v in L)
    # Real Cardano formula for W^3-4W^2-strength=0. Compute the second
    # radical from the product to avoid cancellation in the small term.
    p = -16/3
    q = -128/27-strength
    c = (-q/2 + math.sqrt((q/2)**2 + (p/3)**3))**(1/3)
    W = 4/3 + c - p/(3*c)
    return strength, W


def oracle(z, a, roots):
    for n in range(33):
        v = z**3 - a*z**2 - (1-a)
        if abs(v) <= 1e-10:
            for j, root in enumerate(roots):
                if abs(z-root) <= 1e-8:
                    return j, n
        derivative = 3*z*z-2*a*z
        if abs(derivative) <= 1e-14:
            return 3, n
        if n == 32:
            return 4, n
        z -= v/derivative


def test_module(lib):
    classify = lib.mf08_classify
    classify.argtypes = [ct.POINTER(Bank), ct.c_double, ct.c_double, ct.c_int]
    classify.restype = Result
    lib.mf08_compile.argtypes = [ct.POINTER(Bank)]
    lib.mf08_compile.restype = ct.c_int
    bank = Bank()
    assert lib.mf08_compile(ct.byref(bank)) == 1
    assert bank.channel_rel <= 128*sys.float_info.epsilon
    assert bank.norm_rel <= 128*sys.float_info.epsilon
    strength, W = model_oracle()
    assert math.isclose(bank.strength, strength, rel_tol=2e-15)
    assert math.isclose(bank.w, W, rel_tol=2e-15)
    a = 4/W
    assert math.isclose(bank.a, a, rel_tol=2e-15)
    b = 1-a
    pair = (-b+cmath.sqrt(b*b-4*b))/2
    roots = [1, pair, pair.conjugate()]

    def actual(z, alive=1):
        result = classify(ct.byref(bank), z.real, z.imag, alive)
        return result.kind, result.steps

    rng = random.Random(52401)
    seeds = [complex(rng.uniform(-1.8, 1.8), rng.uniform(-1.8, 1.8))
             for _ in range(5000)]
    seeds += [0, 2*a/3, *roots, 9+12j, 1e11+4j]
    for z in seeds:
        expected = oracle(z, a, roots)
        observed = actual(z)
        if observed != expected:
            raise AssertionError((z, observed, expected))
    assert actual(complex(1e308, 1e308)) == (4, 32)
    assert actual(complex(float("inf"), 1)) == (5, 0)
    assert actual(1, alive=0) == (5, 0)
    print(f"PASS {len(seeds)} basin and iteration checks, plus extreme/invalid inputs")


def main():
    src = Path(__file__).resolve().parents[1] / "src" / "mf08.c"
    with tempfile.TemporaryDirectory() as tmp:
        if sys.platform == "win32":
            name, flags = "test.dll", ["-shared"]
        elif sys.platform == "darwin":
            name, flags = "test.dylib", ["-dynamiclib", "-fPIC"]
        else:
            name, flags = "test.so", ["-shared", "-fPIC"]
        path = Path(tmp)/name
        cc = os.environ.get("CC", "cc")
        subprocess.run([cc, "-std=c11", "-O2", "-ffp-contract=off", *flags,
                        str(src), "-lm", "-o", str(path)], check=True)
        # A child process releases the Windows DLL before temporary cleanup.
        subprocess.run([sys.executable, __file__, str(path)], check=True)


if __name__ == "__main__":
    if len(sys.argv) == 2:
        test_module(ct.CDLL(sys.argv[1]))
    else:
        main()
