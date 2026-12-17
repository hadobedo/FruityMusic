#!/usr/bin/env python3
"""Retrain the bass rumble's kick model and write it into src/radio/rumble.c.

    python3 tests/rumble_train.py           # train, write the model, show the held-out report
    python3 tests/rumble_train.py --check   # train and fail if rumble.c's model differs (it is reproducible)
    python3 tests/rumble_train.py --real DATA --out CANDIDATE
        # train on real recordings (DATA from tests/rumble_train_data.py) plus the synthetic songs; writes a full
        # candidate rumble.c (with rumble.h, rumble_detect.h, game.h) into CANDIDATE and its report on DATA's val
        # split. src/radio/rumble.c is not touched: see tests/rumble_train.md before putting real weights in the repo.

The training itself is C (tests/rumble.c, `rumble_test train` / `train-real`) so it runs the exact detector code the
game does. Synthetic training needs only the standard library and a C compiler (HOST_CC, default cc). Builds go to
$TMPDIR.
"""
import os, re, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "radio", "rumble.c")
BLOCK = re.compile(r"// BEGIN MODEL\n.*?// END MODEL\n", re.S)


def build(src, exe):
    cc = os.environ.get("HOST_CC", "cc")
    subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", os.path.dirname(src), "-o", exe,
                    os.path.join(ROOT, "tests", "rumble.c"), src, "-lm", "-pthread"], check=True)


def real(data, out):
    os.makedirs(out, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="rumble-train-") as tmp:
        exe = os.path.join(tmp, "rumble_test")
        build(SRC, exe)
        res = subprocess.run([exe, "train-real", data], check=True, stdout=subprocess.PIPE, text=True).stdout
        block = BLOCK.search(res)
        if not block:
            sys.exit("rumble_train: no model in the trainer's output")
        src = open(SRC).read()
        old = BLOCK.search(src)
        head = res[:block.start()].strip()
        cand = src[:old.start()] + (head + "\n" if head else "") + block.group(0) + src[old.end():]
        for h in ("rumble.h", "rumble_detect.h", "game.h"):
            shutil.copy(os.path.join(ROOT, "src", "radio", h), os.path.join(out, h))
        open(os.path.join(out, "rumble.c"), "w").write(cand)
        exe2 = os.path.join(tmp, "rumble_test_cand")
        build(os.path.join(out, "rumble.c"), exe2)
        rep = []
        for split in ("tune", "val"):
            rep.append(subprocess.run([exe2, "eval-real", data, split], check=True, stdout=subprocess.PIPE,
                                      text=True).stdout)
        build(SRC, exe)   # the same reports for the model in the repo (synthetic), for comparison
        base = subprocess.run([exe, "eval-real", data, "val"], check=True, stdout=subprocess.PIPE, text=True).stdout
    text = ("candidate (real + synthetic) on the tune split (threshold picked here):\n" + rep[0] +
            "\ncandidate on the val split (never tuned on):\n" + rep[1] +
            "\nthe repo's synthetic-only model on the val split:\n" + base)
    open(os.path.join(out, "report.txt"), "w").write(text)
    print(text, end="")
    print("wrote", os.path.join(out, "rumble.c"))


def main():
    args = sys.argv[1:]
    if "--real" in args:
        data = os.path.abspath(args[args.index("--real") + 1])
        out = os.path.abspath(args[args.index("--out") + 1]) if "--out" in args else sys.exit("--real needs --out DIR")
        return real(data, out)
    check = "--check" in args
    with tempfile.TemporaryDirectory(prefix="rumble-train-") as tmp:
        exe = os.path.join(tmp, "rumble_test")
        build(SRC, exe)
        out = subprocess.run([exe, "train"], check=True, capture_output=True, text=True).stdout
    print(out, end="")
    block = BLOCK.search(out)
    if not block:
        sys.exit("rumble_train: no model in the trainer's output")
    src = open(SRC).read()
    old = BLOCK.search(src)
    if not old:
        sys.exit("rumble_train: no '// BEGIN MODEL' ... '// END MODEL' block in rumble.c")
    if old.group(0) == block.group(0):
        print("rumble.c already has this model")
        return
    if check:
        sys.exit("rumble_train: rumble.c's model differs from a fresh training run")
    open(SRC, "w").write(src[:old.start()] + block.group(0) + src[old.end():])
    print("wrote the model into", os.path.relpath(SRC, ROOT), "(rebuild and run make check)")


if __name__ == "__main__":
    main()
