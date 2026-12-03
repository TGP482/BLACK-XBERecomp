"""Check PNR1/PBA1 files against the rules pb::ParseModel / pb::ParseAudio enforce in libmain.so.
usage: python3 -I validate.py FILE..."""
import math, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pnr1

def fin(x, lim=1e5):
    return math.isfinite(x) and abs(x) <= lim

def check_model(b):
    m = pnr1.read(b)                     # structure, sizes, geometry_end, trailing data
    nb, nv, ni = len(m["bones"]), len(m["verts"]), len(m["idx"])
    assert 0 < nb <= 256 and 0 < nv <= 1_000_000 and 0 < ni <= 3_000_000 and ni % 3 == 0
    assert 0 < len(m["clips"]) <= 1024 and 0 < m["tw"] <= 8192 and 0 < m["th"] <= 8192
    assert all(fin(x) for x in m["root"])
    for i, (p, A, B) in enumerate(m["bones"]):
        assert -1 <= p < i, "hierarchy"
        assert all(fin(x) for x in A + B)
    for v in m["verts"]:
        assert all(fin(x) for x in v[:12]), "nonfinite vertex"
        assert all(0 <= v[12 + k] < nb for k in range(4)), "skin influence"
        w = v[16:20]
        assert all(x >= 0 for x in w) and abs(sum(w) - 1) <= 1e-4, "weight sum"
        assert v[20] & ~(2 | 32 | 64 | 128 | 256 | 512) == 0, "unknown flag"
    assert max(m["idx"]) < nv, "triangle index"
    for c in m["clips"]:
        assert len(c["tracks"]) <= nb and fin(c["dur"]) and c["dur"] >= 0
        seen = set()
        for t in c["tracks"]:
            assert t["bone"] < nb and t["bone"] not in seen; seen.add(t["bone"])
            assert t["flags"] <= 255 and fin(t["a"]) and t["a"] >= 0 and t["b"] == 0 and fin(t["c"]) and t["c"] >= 0
            assert t["ones"] == (1, 1, 1), "interpolation"
            n = len(t["times"]); assert 1 <= n <= 100000, "empty key times"
            assert all(fin(x) and x >= 0 for x in t["times"])
            assert all(t["times"][i] < t["times"][i + 1] for i in range(n - 1)), "unordered"
            for bit, const, key in ((1, 16, "T"), (2, 32, "R"), (4, 64, "S")):
                want = (1 if t["flags"] & const else n) if t["flags"] & bit else 0
                assert len(t[key]) == want, "key count %s" % key
            if not (t["flags"] & 8) and n != 1:
                assert t["c"] > 0, "uniform interval"
            for q in t["R"]:
                assert sum(x * x for x in q) > 1e-6 and all(fin(x) for x in q), "quaternion"
            for v in t["T"] + t["S"]:
                assert all(fin(x) for x in v)
    return m

def check_audio(b):
    assert b[:4] == b"PBA1"
    n, = struct.unpack_from("<I", b, 4); assert 0 < n <= 256, "empty bank"
    o, names = 8, set()
    for _ in range(n):
        nl, sz = struct.unpack_from("<2I", b, o); o += 8
        name = b[o:o + nl]; o += nl
        assert name not in names, "duplicate sound"; names.add(name)
        w = b[o:o + sz]; o += sz
        assert w[:4] == b"RIFF" and w[8:12] == b"WAVE"
        fmt, ch, rate, _, _, bits = struct.unpack_from("<HHIIHH", w, 20)
        assert fmt == 1 and ch in (1, 2) and bits in (8, 16) and 4000 <= rate <= 60928, "PCM"
        assert struct.unpack_from("<I", w, 4)[0] + 8 == len(w), "WAV size"
    assert o == len(b), "trailing data"
    return n

if __name__ == "__main__":
    bad = 0
    for p in sys.argv[1:]:
        b = open(p, "rb").read()
        try:
            if b[:4] == b"PNR1":
                m = check_model(b); info = "%d bones %d verts %d clips" % (len(m["bones"]), len(m["verts"]), len(m["clips"]))
            elif b[:4] == b"PBA1":
                info = "%d sounds" % check_audio(b)
            else:
                info = "kept as is"
            print("OK  ", os.path.basename(p), info)
        except AssertionError as e:
            bad += 1; print("FAIL", os.path.basename(p), e)
    sys.exit(1 if bad else 0)
