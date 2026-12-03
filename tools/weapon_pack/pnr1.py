"""PNR1 model reader/writer for the BLACK recomp Android mod (pb::ParseModel layout).

Layout (little endian), decoded from libmain.so pb::ParseModel:
  'PNR1' u32 version=1 u32 total_size
  u32 bones(<=256) u32 verts(<=1e6) u32 indices(<=3e6, %3==0) u32 clips(<=1024)
  u32 tex_w(<=8192) u32 tex_h(<=8192) u32 geometry_end (offset where texture starts)
  f32[12] root 3x4 matrix
  bones*100: i32 parent(-1..i-1) f32[12] matrixA f32[12] matrixB
  verts*84 : f32 pos[3] nrm[3] uv[2] f32 v4[4] u32 bone[4] f32 weight[4] u32 extra
  u32 index[indices]
  clips: u32 ntracks(<=bones) f32 duration u32 namelen(<=4096) char name[namelen]
     tracks: u32 bone u32 flags(<=255) f32 a(>=0) f32 b(==0) f32 c(>=0) u32 1 u32 1 u32 1
             u32 n f32 times[n]; u32 n vec3 T[n]; u32 n vec4 R[n]; u32 n vec3 S[n]
  u8 rgba[tex_w*tex_h*4]   (BGRA order in practice)
"""
import struct

class R:
    def __init__(s, b): s.b, s.o = b, 0
    def u(s, n=1):
        v = struct.unpack_from("<%dI" % n, s.b, s.o); s.o += 4 * n; return v if n > 1 else v[0]
    def i(s):
        v = struct.unpack_from("<i", s.b, s.o)[0]; s.o += 4; return v
    def f(s, n=1):
        v = struct.unpack_from("<%df" % n, s.b, s.o); s.o += 4 * n; return v if n > 1 else v[0]
    def raw(s, n):
        v = s.b[s.o:s.o + n]; s.o += n; return v

def read(b):
    r = R(b)
    assert r.raw(4) == b"PNR1"
    ver, total = r.u(2); assert ver == 1 and total == len(b)
    nb, nv, ni, nc, tw, th, gend = r.u(7)
    m = {"root": r.f(12), "bones": [], "verts": [], "clips": [], "tw": tw, "th": th}
    for _ in range(nb):
        m["bones"].append((r.i(), r.f(12), r.f(12)))
    for _ in range(nv):
        m["verts"].append(struct.unpack_from("<8f4f4I4fI", b, r.o)); r.o += 84
    m["idx"] = struct.unpack_from("<%dI" % ni, b, r.o); r.o += 4 * ni
    for _ in range(nc):
        nt = r.u(); dur = r.f(); nl = r.u(); name = r.raw(nl).decode("latin1")
        tracks = []
        for _ in range(nt):
            bone, flags = r.u(2); a, bb, c = r.f(3); ones = r.u(3)
            n = r.u(); times = r.f(n) if n else ()
            if n == 1: times = (times,)
            def arr(k):
                n = r.u(); v = [r.f(k) for _ in range(n)]; return v
            T = arr(3); Rq = arr(4); S = arr(3)
            tracks.append({"bone": bone, "flags": flags, "a": a, "b": bb, "c": c, "ones": ones,
                           "times": times, "T": T, "R": Rq, "S": S})
        m["clips"].append({"name": name, "dur": dur, "tracks": tracks})
    assert r.o == gend, (r.o, gend)
    m["tex"] = r.raw(tw * th * 4)
    assert r.o == len(b)
    return m

def write(m):
    out = bytearray()
    P = lambda fmt, *v: out.extend(struct.pack("<" + fmt, *v))
    body = bytearray()
    def B(fmt, *v): body.extend(struct.pack("<" + fmt, *v))
    B("12f", *m["root"])
    for p, A, Bm in m["bones"]:
        B("i12f12f", p, *A, *Bm)
    for v in m["verts"]:
        B("8f4f4I4fI", *v)
    B("%dI" % len(m["idx"]), *m["idx"])
    for c in m["clips"]:
        nm = c["name"].encode("latin1")
        B("IfI", len(c["tracks"]), c["dur"], len(nm)); body.extend(nm)
        for t in c["tracks"]:
            B("II3f3I", t["bone"], t["flags"], t["a"], t["b"], t["c"], *t["ones"])
            B("I", len(t["times"])); B("%df" % len(t["times"]), *t["times"])
            for key, k in (("T", 3), ("R", 4), ("S", 3)):
                B("I", len(t[key]))
                for x in t[key]: B("%df" % k, *x)
    hdr = 4 + 4 + 4 + 7 * 4
    gend = hdr + len(body)
    total = gend + len(m["tex"])
    out.extend(b"PNR1"); P("II", 1, total)
    P("7I", len(m["bones"]), len(m["verts"]), len(m["idx"]), len(m["clips"]), m["tw"], m["th"], gend)
    out.extend(body); out.extend(m["tex"])
    return bytes(out)
