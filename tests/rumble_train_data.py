#!/usr/bin/env python3
"""Fetch and build the real-recording training set for the bass rumble's kick model.

    python3 tests/rumble_train_data.py fetch  DIR   # download the sources (only what's used) into DIR/raw
    python3 tests/rumble_train_data.py build  DIR   # mix them into DIR/clips + DIR/manifest.tsv
    python3 tests/rumble_train_data.py all    DIR

Every source is CC BY 4.0 or CC0 / public domain; see tests/rumble_train.md for what each one is, its license and
how its kick labels were made. Nothing here is uploaded anywhere and nothing is written into the repo. Needs
python3 (numpy) and ffmpeg. Seeded: the same downloads give the same clips.

Not used, on purpose: ENST-Drums, IDMT-SMT-*, MDB Drums, MedleyDB (kept for independent testing), anything from
Jellyfin (separate evaluation), and RBMA13 (its audio is "all rights reserved").
"""
import csv, hashlib, io, json, os, random, struct, subprocess, sys, tarfile, urllib.parse, urllib.request, zipfile, zlib
from concurrent.futures import ThreadPoolExecutor

import numpy as np

SR = 48000
UA = {"User-Agent": "rumble-train-data/1"}

# Google's own copy (Zenodo record 4300943 has the same files but rate-limits range reads)
EGMD_ZIP = "https://storage.googleapis.com/magentadata/datasets/e-gmd/v1.0.0/e-gmd-v1.0.0.zip"
EGMD_CSV = "https://storage.googleapis.com/magentadata/datasets/e-gmd/v1.0.0/e-gmd-v1.0.0.csv"
# Split by drummer (one person = one group): never in two splits.
EGMD_SPLIT = {"drummer1": "train", "drummer4": "train", "drummer5": "train", "drummer7": "train", "drummer8": "train",
              "drummer10": "train", "drummer9": "tune", "drummer3": "val", "drummer6": "val"}
EGMD_MINUTES = {"train": 330, "tune": 45, "val": 75}   # of drum audio (kit renders, up to 2 per performance) per split

GUITARSET = "https://zenodo.org/api/records/3371780/files/audio_mono-mic.zip/content"
VOCALSET = "https://zenodo.org/api/records/1193957/files/VocalSet.zip/content"   # (v1.1, 2 GB; same license)
NSYNTH = "http://download.magenta.tensorflow.org/datasets/nsynth/nsynth-test.jsonwav.tar.gz"
ARCHIVE = "https://archive.org"
# Musopen's own uploads. musopen-chopin: uploaded by Musopen (aaron@musopen.org), CC0. The Brahms premixes: the
# Musopen Kickstarter orchestra recordings, CC0 on the item.
MUSOPEN = [("musopen-chopin", "cc0"), ("musopen-brahms-symphony-premix", "cc0")]


def log(*a):
    print(*a, file=sys.stderr, flush=True)


def get(url, rng=None, tries=5):
    h = dict(UA)
    if rng: h["Range"] = "bytes=%d-%d" % rng
    for t in range(tries):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=h), timeout=120) as r:
                data = r.read()
            if rng and len(data) != rng[1] - rng[0] + 1:
                raise IOError("short range read")
            return data
        except Exception as e:  # (zenodo throttles now and then)
            if t == tries - 1: raise
            log("  retry", url[:80], e)
            import time; time.sleep(5 * (t + 1))


def download(url, path):
    if os.path.exists(path): return path
    tmp = path + ".part"
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=300) as r, open(tmp, "wb") as f:
        while True:
            b = r.read(1 << 20)
            if not b: break
            f.write(b)
    os.replace(tmp, path)
    return path


class HttpFile(io.RawIOBase):
    """A seekable read-only view of a remote file (HTTP range requests), enough for zipfile's central directory."""
    def __init__(self, url, size):
        self.url, self.size, self.pos = url, size, 0
    def seekable(self): return True
    def readable(self): return True
    def tell(self): return self.pos
    def seek(self, off, whence=0):
        self.pos = off if whence == 0 else self.pos + off if whence == 1 else self.size + off
        return self.pos
    def read(self, n=-1):
        if n < 0: n = self.size - self.pos
        n = min(n, self.size - self.pos)
        if n <= 0: return b""
        b = get(self.url, (self.pos, self.pos + n - 1)); self.pos += len(b); return b
    def readinto(self, b):
        d = self.read(len(b)); b[:len(d)] = d; return len(d)


def remote_size(url):
    req = urllib.request.Request(url, headers=dict(UA, Range="bytes=0-0"))
    with urllib.request.urlopen(req, timeout=60) as r:
        return int(r.headers["Content-Range"].split("/")[1])


def zip_index(url):
    zf = zipfile.ZipFile(io.BufferedReader(HttpFile(url, remote_size(url)), 1 << 22))
    return {i.filename: i for i in zf.infolist()}


def zip_member(url, info):
    """One member of a remote zip, by its local header (one or two range requests)."""
    head = get(url, (info.header_offset, info.header_offset + 29))
    nlen, xlen = struct.unpack("<HH", head[26:30])
    start = info.header_offset + 30 + nlen + xlen
    data = get(url, (start, start + info.compress_size - 1))
    if info.compress_type == zipfile.ZIP_STORED: return data
    if info.compress_type == zipfile.ZIP_DEFLATED: return zlib.decompress(data, -15)
    raise IOError("compression %d" % info.compress_type)


def to48k_mono(src_bytes_or_path, dst, seconds=None, channel=None):
    """Any audio -> 48 kHz mono 16-bit WAV (ffmpeg), optionally the first `seconds`."""
    args = ["ffmpeg", "-nostdin", "-loglevel", "error", "-y"]
    if isinstance(src_bytes_or_path, bytes): args += ["-i", "pipe:0"]
    else: args += ["-i", src_bytes_or_path]
    if seconds: args += ["-t", str(seconds)]
    af = "pan=mono|c0=c%d" % channel if channel is not None else None
    if af: args += ["-af", af]
    else: args += ["-ac", "1"]
    args += ["-ar", str(SR), "-c:a", "pcm_s16le", dst + ".part.wav"]
    subprocess.run(args, input=src_bytes_or_path if isinstance(src_bytes_or_path, bytes) else None, check=True)
    os.replace(dst + ".part.wav", dst)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""): h.update(b)
    return h.hexdigest()


# ---- MIDI: kick note times (E-GMD is General MIDI drums, kick = 36 (and 35)) ----
def midi_kicks(data):
    if data[:4] != b"MThd": raise ValueError("not MIDI")
    fmt, ntrk, div = struct.unpack(">HHH", data[8:14])
    pos, events, tempos = 14, [], []
    for _ in range(ntrk):
        assert data[pos:pos + 4] == b"MTrk"
        ln = struct.unpack(">I", data[pos + 4:pos + 8])[0]; p, end, tick, run = pos + 8, pos + 8 + ln, 0, 0
        while p < end:
            v = 0
            while True:
                c = data[p]; p += 1; v = (v << 7) | (c & 0x7F)
                if c < 0x80: break
            tick += v
            st = data[p]
            if st == 0xFF:
                typ = data[p + 1]; p += 2; l = 0
                while True:
                    c = data[p]; p += 1; l = (l << 7) | (c & 0x7F)
                    if c < 0x80: break
                if typ == 0x51: tempos.append((tick, int.from_bytes(data[p:p + 3], "big")))
                p += l; continue
            if st in (0xF0, 0xF7):
                p += 1; l = 0
                while True:
                    c = data[p]; p += 1; l = (l << 7) | (c & 0x7F)
                    if c < 0x80: break
                p += l; continue
            if st & 0x80: run = st; p += 1
            hi = run & 0xF0
            if hi in (0xC0, 0xD0): d1 = data[p]; p += 1; continue
            d1, d2 = data[p], data[p + 1]; p += 2
            if hi == 0x90 and d2 > 0 and d1 in (35, 36): events.append((tick, d2))
        pos = end
    tempos.sort(); tempos = tempos or [(0, 500000)]
    if tempos[0][0] != 0: tempos.insert(0, (0, 500000))
    out = []
    for tick, vel in sorted(events):   # ticks -> seconds through the tempo map
        t, last_tick, us = 0.0, 0, tempos[0][1]
        for tt, tu in tempos[1:]:
            if tt >= tick: break
            t += (tt - last_tick) * us / 1e6 / div; last_tick, us = tt, tu
        out.append((t + (tick - last_tick) * us / 1e6 / div, vel))
    return out


# ---- fetch ----
def fetch_egmd(root):
    d = os.path.join(root, "raw", "egmd"); os.makedirs(os.path.join(d, "wav"), exist_ok=True)
    csvp = download(EGMD_CSV, os.path.join(d, "e-gmd-v1.0.0.csv"))
    rows = list(csv.DictReader(open(csvp)))
    rnd = random.Random(1234)
    byperf = {}
    for r in rows:
        if r["drummer"] in EGMD_SPLIT and float(r["duration"]) >= 6: byperf.setdefault(r["id"], []).append(r)
    perfs = sorted(byperf); rnd.shuffle(perfs)
    want, mins = [], {k: 0.0 for k in EGMD_MINUTES}
    per_drummer = {}
    for pid in perfs:   # round-robin-ish: no drummer more than ~45 % of its split's minutes
        rs = byperf[pid]; dr = rs[0]["drummer"]; sp = EGMD_SPLIT[dr]
        dur = min(float(rs[0]["duration"]), 60)
        if mins[sp] >= EGMD_MINUTES[sp] or (sp == "train" and per_drummer.get(dr, 0) > 0.45 * EGMD_MINUTES[sp]): continue
        kits = sorted(rs, key=lambda r: r["kit_name"]); rnd.shuffle(kits)
        for r in kits[:2]: want.append(r)
        n = len(kits[:2]); mins[sp] += n * dur / 60; per_drummer[dr] = per_drummer.get(dr, 0) + n * dur / 60
    log("E-GMD: %d renders, minutes per split %s" % (len(want), {k: round(v) for k, v in mins.items()}))
    todo = [r for r in want if not os.path.exists(os.path.join(d, "wav", r["audio_filename"].replace("/", "__")))]
    if todo:
        log("E-GMD: reading the zip's index (%d to fetch)" % len(todo))
        idx = zip_index(EGMD_ZIP)
        def one(r):
            dst = os.path.join(d, "wav", r["audio_filename"].replace("/", "__"))
            pre = "e-gmd-v1.0.0/"
            mid = zip_member(EGMD_ZIP, idx[pre + r["midi_filename"]])
            open(dst[:-4] + ".midi", "wb").write(mid)
            to48k_mono(zip_member(EGMD_ZIP, idx[pre + r["audio_filename"]]), dst, seconds=60)
            return dst
        with ThreadPoolExecutor(8) as ex:
            for k, _ in enumerate(ex.map(one, todo)):
                if k % 50 == 0: log("  %d/%d" % (k, len(todo)))
    with open(os.path.join(d, "selected.tsv"), "w") as f:
        f.write("drummer\tsplit\tid\tkit\tstyle\tbpm\tbeat_type\tfile\n")
        for r in want:
            f.write("\t".join([r["drummer"], EGMD_SPLIT[r["drummer"]], r["id"], r["kit_name"], r["style"], r["bpm"],
                               r["beat_type"], r["audio_filename"].replace("/", "__")]) + "\n")


def fetch_zip_subset(url, root, name, pick, seconds=None):
    d = os.path.join(root, "raw", name); os.makedirs(d, exist_ok=True)
    done = os.path.join(d, ".done")
    if os.path.exists(done): return
    idx = zip_index(url)
    names = sorted(n for n in idx if pick(n))
    log("%s: %d files" % (name, len(names)))
    def one(n):
        dst = os.path.join(d, n.replace("/", "__").rsplit(".", 1)[0] + ".wav")
        if not os.path.exists(dst): to48k_mono(zip_member(url, idx[n]), dst, seconds=seconds)
    with ThreadPoolExecutor(8) as ex: list(ex.map(one, names))
    open(done, "w").write("ok\n")


def fetch_zip_whole(url, root, name, pick, seconds=None):
    """Like fetch_zip_subset, but one plain download of the zip (Zenodo rate-limits many range reads); the zip is
    deleted once the picked files are converted."""
    d = os.path.join(root, "raw", name); os.makedirs(d, exist_ok=True)
    done = os.path.join(d, ".done")
    if os.path.exists(done): return
    zp = download(url, os.path.join(d, "source.zip"))
    with zipfile.ZipFile(zp) as zf:
        names = sorted(n for n in zf.namelist() if pick(n))
        log("%s: %d files" % (name, len(names)))
        def one(n):
            dst = os.path.join(d, n.replace("/", "__").rsplit(".", 1)[0] + ".wav")
            if not os.path.exists(dst): to48k_mono(zf.read(n), dst, seconds=seconds)
        for n in names: one(n)
    os.remove(zp)
    open(done, "w").write("ok\n")


def fetch_nsynth(root):
    d = os.path.join(root, "raw", "nsynth"); os.makedirs(d, exist_ok=True)
    if os.path.exists(os.path.join(d, ".done")): return
    tgz = download(NSYNTH, os.path.join(d, "nsynth-test.jsonwav.tar.gz"))
    with tarfile.open(tgz) as t:
        meta = None
        for m in t:
            if m.name.endswith("examples.json"): meta = json.load(t.extractfile(m)); break
        keep = {k for k, v in meta.items() if v["instrument_family_str"] in ("bass", "keyboard", "guitar", "string")
                and v["pitch"] <= 60}
        json.dump({k: meta[k] for k in sorted(keep)}, open(os.path.join(d, "examples.json"), "w"), indent=0)
    with tarfile.open(tgz) as t:
        for m in t:
            b = os.path.basename(m.name)
            if b.endswith(".wav") and b[:-4] in keep:
                dst = os.path.join(d, b)
                if not os.path.exists(dst): to48k_mono(t.extractfile(m).read(), dst)
    os.remove(tgz)   # (~1 GB; only the bass-range notes are kept)
    open(os.path.join(d, ".done"), "w").write("ok\n")


def fetch_musopen(root):
    for ident, lic in MUSOPEN:
        d = os.path.join(root, "raw", ident); os.makedirs(d, exist_ok=True)
        if os.path.exists(os.path.join(d, ".done")): continue
        meta = json.loads(get("%s/metadata/%s" % (ARCHIVE, ident)))
        json.dump(meta["metadata"], open(os.path.join(d, "item_metadata.json"), "w"), indent=1)
        assert "publicdomain/zero" in meta["metadata"].get("licenseurl", ""), ident
        files = sorted(f["name"] for f in meta["files"] if f["name"].endswith(".mp3"))
        if ident == "musopen-brahms-symphony-premix": files = [f for f in files if f.endswith(".L.mp3")]
        else: files = files[::4]   # every fourth Chopin piece (~50), first 4 minutes
        log("%s: %d files" % (ident, len(files)))
        def one(n):
            dst = os.path.join(d, n.rsplit(".", 1)[0].replace("/", "_") + ".wav")
            if not os.path.exists(dst):
                url = "%s/download/%s/%s" % (ARCHIVE, ident, urllib.parse.quote(n))
                to48k_mono(get(url), dst, seconds=900 if "brahms" in ident else 240)
        with ThreadPoolExecutor(4) as ex: list(ex.map(one, files))
        open(os.path.join(d, ".done"), "w").write("ok\n")


def fetch(root):
    fetch_egmd(root)
    # GuitarSet: 6 players, solo and comping (mono mic), half the files. VocalSet: 20 singers, 1 in 6 files of the male
    # singers and 1 in 10 of the female ones (male voices reach the bass band).
    def hsel(n, k): return int(hashlib.md5(n.encode()).hexdigest(), 16) % k == 0
    fetch_zip_whole(GUITARSET, root, "guitarset", lambda n: n.endswith(".wav") and hsel(n, 2))
    def vs(n):
        if not n.endswith(".wav") or "__MACOSX" in n: return False
        return hsel(n, 6) if "/male" in n.lower() else hsel(n, 10)
    fetch_zip_whole(VOCALSET, root, "vocalset", vs, seconds=30)
    fetch_nsynth(root)
    fetch_musopen(root)
    with open(os.path.join(root, "raw", "SHA256SUMS"), "w") as f:
        for dp, _, fs in sorted(os.walk(os.path.join(root, "raw"))):
            for n in sorted(fs):
                if n.endswith((".wav", ".midi", ".csv", ".json")):
                    p = os.path.join(dp, n); f.write("%s  %s\n" % (sha256(p), os.path.relpath(p, root)))


# ---- build: mix drums and backing into clips with kick labels ----
def readwav(p):
    with open(p, "rb") as f: b = f.read()
    i = b.find(b"data"); n = struct.unpack("<I", b[i + 4:i + 8])[0]
    return np.frombuffer(b[i + 8:i + 8 + n], dtype="<i2").astype(np.float32) / 32768.0


def lowpass_env_db(x):
    """Bass level (dB) every 5 ms: a 120 Hz 4th-order low-pass, then 5 ms power (for "is this kick loud enough")."""
    from scipy.signal import butter, sosfilt
    y = sosfilt(butter(4, 120, fs=SR, output="sos"), x)
    n = len(y) // 240
    return 10 * np.log10((y[:n * 240].reshape(n, 240) ** 2).mean(1) + 1e-10)


def split_of(name, key, buckets):
    h = int(hashlib.sha1(("%s:%s" % (name, key)).encode()).hexdigest(), 16) % 100
    return "val" if h < buckets[0] else "tune" if h < buckets[0] + buckets[1] else "train"


def backing_pool(root):
    """Real recordings with no drums, each with its group (performer / piece) and split."""
    raw, pool = os.path.join(root, "raw"), []
    gd = os.path.join(raw, "guitarset")
    for n in sorted(os.listdir(gd)) if os.path.isdir(gd) else []:
        if n.endswith(".wav"):   # 00_BN1-129-Eb_comp_mic.wav: player 00..05; player 05 is val, 04 tune
            pl = n.split("__")[-1][:2]
            pool.append(("guitarset", "player" + pl, {"05": "val", "04": "tune"}.get(pl, "train"), os.path.join(gd, n)))
    vd = os.path.join(raw, "vocalset")
    for n in sorted(os.listdir(vd)) if os.path.isdir(vd) else []:
        if n.endswith(".wav"):
            singer = next((p for p in n.split("__") if p[:4] in ("male", "fema")), "unknown")
            pool.append(("vocalset", singer, split_of("vocalset", singer, (20, 10)), os.path.join(vd, n)))
    for ident, _ in MUSOPEN:
        md = os.path.join(raw, ident)
        for n in sorted(os.listdir(md)) if os.path.isdir(md) else []:
            if n.endswith(".wav"):
                if "brahms" in ident:   # one symphony each: 1, 2 train, 3 tune, 4 val
                    no = n.split("No._")[1][0]
                    sp = {"3": "tune", "4": "val"}.get(no, "train")
                else: sp = split_of("chopin", n, (20, 10))
                pool.append((ident, n, sp, os.path.join(md, n)))
    return pool


def bassline(root, rnd, split, seconds):
    """A line of bass-range notes from one NSynth instrument (its test set: bass notes there are synth and electronic
    instruments; guitar, keyboard and string notes are acoustic or electronic recordings), no drums."""
    d = os.path.join(root, "raw", "nsynth")
    meta = json.load(open(os.path.join(d, "examples.json")))
    insts = sorted({v["instrument_str"] for v in meta.values()})
    mine = [i for i in insts if split_of("nsynth", i, (20, 10)) == split] or insts
    inst = rnd.choice(mine)
    notes = sorted(k for k, v in meta.items() if v["instrument_str"] == inst)
    x = np.zeros(int(seconds * SR), np.float32)
    bpm = rnd.uniform(70, 170); step = 60 / bpm / 2 * rnd.choice([1, 1, 2, 4])
    t = rnd.uniform(0, 0.3)
    while t < seconds:
        n = readwav(os.path.join(d, rnd.choice(notes) + ".wav"))
        ln = int(min(len(n), step * rnd.choice([0.5, 0.9, 1, 1, 2]) * SR))
        seg = n[:ln] * np.minimum(1, np.linspace(ln / 480.0, 0, ln))   # 10 ms release at the cut
        i = int(t * SR); e = min(len(x), i + ln); x[i:e] += seg[:e - i]
        t += step * rnd.choice([1, 1, 1, 2])
    return x, "nsynth:" + inst


def db(x):
    return 10 * np.log10(np.mean(x.astype(np.float64) ** 2) + 1e-12)


def build(root):
    raw = os.path.join(root, "raw"); out = os.path.join(root, "clips"); os.makedirs(out, exist_ok=True)
    every = int(os.environ.get("RUMBLE_DATA_EVERY", "1"))   # (a quick smaller build, for testing this script)
    sel = list(csv.DictReader(open(os.path.join(raw, "egmd", "selected.tsv")), delimiter="\t"))[::every]
    pool = backing_pool(root)
    rnd = random.Random(777)
    man = open(os.path.join(root, "manifest.tsv"), "w")
    man.write("clip\tsplit\tkind\tdrums_group\tbacking_group\tseconds\tkicks\tcare\n")
    lab = open(os.path.join(root, "labels.tsv"), "w")   # clip, kick sample, care
    nclip = 0

    def emit(kind, split, x, kicks, dg, bg):
        nonlocal nclip
        name = "c%05d" % nclip; nclip += 1
        x = np.clip(x, -1, 1)
        (np.round(x * 32767).astype("<i2")).tofile(os.path.join(out, name + ".s16"))
        for s, c in kicks: lab.write("%s\t%d\t%d\n" % (name, s, c))
        man.write("%s\t%s\t%s\t%s\t%s\t%.2f\t%d\t%d\n" % (name, split, kind, dg, bg, len(x) / SR, len(kicks),
                                                         sum(c for _, c in kicks)))

    def backing(split, seconds):
        cands = [p for p in pool if p[2] == split]
        u = rnd.random()
        if u < 0.35 or not cands: return bassline(root, rnd, split, seconds)
        src, grp, _, path = rnd.choice(cands)
        y = readwav(path)
        if len(y) < seconds * SR:
            y = np.tile(y, int(seconds * SR / max(len(y), 1)) + 1)
        o = rnd.randrange(0, len(y) - int(seconds * SR) + 1)
        y = y[o:o + int(seconds * SR)].copy()
        if rnd.random() < 0.4:   # often add a real bass line under it too
            b, bg = bassline(root, rnd, split, seconds)
            y += b * 10 ** ((db(y) - db(b) + rnd.uniform(-6, 6)) / 20)
            return y, "%s:%s+%s" % (src, grp, bg)
        return y, "%s:%s" % (src, grp)

    for k, r in enumerate(sel):
        p = os.path.join(raw, "egmd", "wav", r["file"])
        if not os.path.exists(p): continue
        drums = readwav(p)
        kicks = midi_kicks(open(p[:-4] + ".midi", "rb").read())
        secs = len(drums) / SR
        if not kicks and secs < 8: continue
        u = rnd.random()   # 15 % drums alone, the rest over backing at -12..+9 dB (backing against drums)
        if u < 0.15: x, bg = drums.copy(), "none"
        else:
            y, bg = backing(r["split"], secs + 0.1)
            y = y[:len(drums)]
            x = drums + y * 10 ** ((db(drums) - db(y) + rnd.uniform(-12, 9)) / 20)
        g = 10 ** ((rnd.uniform(-34, -6) - 10 * np.log10(np.max(x ** 2) + 1e-12)) / 20)   # peak at -34..-6 dBFS
        x = x * g
        env = lowpass_env_db(drums * g)
        ks = []
        for t, vel in kicks:
            s = int(round(t * SR))
            if s >= len(x): continue
            f = s // 240
            lvl = env[f:f + 8].max() if f < len(env) else -100   # the kick's bass within 40 ms (drums alone)
            ks.append((s, int(lvl > -47)))   # (-47 dB 5 ms power ~ the synthetic set's -44 dB amplitude)
        emit("drums", r["split"], x.astype(np.float32), ks, r["drummer"] + ":" + r["id"] + ":" + r["kit"], bg)
        if k % 100 == 0: log("build: %d/%d" % (k, len(sel)))
    # backing alone: real music with no drums at all (every kick here is a false one)
    for split, n in (("train", 160), ("tune", 25), ("val", 40)):
        for _ in range(n // every):
            y, bg = backing(split, 30)
            y *= 10 ** ((rnd.uniform(-30, -4) - 10 * np.log10(np.max(y ** 2) + 1e-12)) / 20)
            emit("nodrums", split, y.astype(np.float32), [], "none", bg)
    man.close(); lab.close()
    log("build: %d clips in %s" % (nclip, out))


def main():
    if len(sys.argv) != 3 or sys.argv[1] not in ("fetch", "build", "all"): sys.exit(__doc__)
    root = os.path.abspath(sys.argv[2])
    if root.startswith("/tmp"): sys.exit("not in /tmp (RAM-backed here): use $TMPDIR")
    if sys.argv[1] in ("fetch", "all"): fetch(root)
    if sys.argv[1] in ("build", "all"): build(root)


if __name__ == "__main__":
    main()
