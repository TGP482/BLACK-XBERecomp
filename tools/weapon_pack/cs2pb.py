"""Convert a CS 1.6 view model (v_*.mdl) plus its sounds into the BLACK recomp Android mod's
weapon files (PB_<SLOT>_HANDS.bin and PB_<SLOT>_AUDIO.bin), reusing the slot's own WEAPON,
ATTACHMENT and SCOPE files.

usage: python3 -I cs2pb.py CONFIG.json SRC_DIR ORIGINAL_PB_DIR OUT_DIR
"""
import io, json, math, os, struct, sys, wave
import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import goldsrc, pnr1

ROOT = (0.0, -0.0254, 0.0, 0.0, 0.0, 0.0, 0.0254, 0.0, 0.0254, 0.0, 0.0, 0.0)  # GoldSrc inches -> view metres
ATLAS_W = 2048
ATLAS_MAX_H = 1016   # + the 1-texel stub row stays within a 1024 power-of-two atlas
HAND_TEXTURES = {"ava_hands.bmp", "ava_arms.bmp", "plastic.bmp", "numpad.bmp", "gps.bmp", "buttons.bmp"}
FLAG_CHROME, FLAG_ADDITIVE, FLAG_HANDS = 2, 32, 512
PAD = 2

# ---------------------------------------------------------------- atlas -----------------------
def pack_atlas(textures, used):
    """Shelf-pack the used textures into a 2048-wide atlas, shrinking until it fits 1024 high.
    Returns (rgba array HxWx4, {tex_index: (x, y, w, h)} in pixels)."""
    order = sorted(used, key=lambda i: -textures[i]["h"])
    for scale in (1.0, 0.875, 0.75, 0.625, 0.5, 0.4, 0.3):
        sizes = {}
        for i in order:
            t = textures[i]
            s = scale
            if t["name"].lower() in HAND_TEXTURES:
                s = min(scale, 0.5)          # the watch/arm sheets matter less than the gun
            sizes[i] = (max(4, int(t["w"] * s)), max(4, int(t["h"] * s)))
        x = y = shelf = 0
        rects = {}
        ok = True
        for i in order:
            w, h = sizes[i]
            if x + w + 2 * PAD > ATLAS_W:
                x, y, shelf = 0, y + shelf, 0
            rects[i] = (x + PAD, y + PAD, w, h)
            x += w + 2 * PAD
            shelf = max(shelf, h + 2 * PAD)
            if y + shelf > ATLAS_MAX_H:
                ok = False
                break
        if ok:
            break
    else:
        raise RuntimeError("textures do not fit the atlas")
    H = y + shelf
    H = min(ATLAS_MAX_H, max(256, ((H + 7) // 8) * 8))
    atlas = np.zeros((H, ATLAS_W, 4), np.uint8)
    for i, (x, y, w, h) in rects.items():
        img = Image.fromarray(textures[i]["rgba"], "RGBA")
        if img.size != (w, h):
            img = img.resize((w, h), Image.LANCZOS)
        a = np.asarray(img)
        # pad by edge-extending so linear filtering never reaches a neighbour
        a = np.pad(a, ((PAD, PAD), (PAD, PAD), (0, 0)), mode="edge")
        atlas[y - PAD:y + h + PAD, x - PAD:x + w + PAD] = a
    return atlas, rects

# ---------------------------------------------------------------- model ------------------------
def build_model(mdl, clips_spec, body=None):
    bones = mdl.bones
    rest = mdl.default_pose()
    G = goldsrc.Model.globals_of(bones, rest)
    Ginv = [np.linalg.inv(g) for g in G]

    pb_bones = []
    for j, b in enumerate(bones):
        L = goldsrc.quat_mat(rest[j][1], rest[j][0])
        pb_bones.append((b["parent"], tuple(L[:3].ravel()), tuple(Ginv[j][:3].ravel())))

    tris = mdl.meshes(body)
    used = sorted({t for t, _ in tris})
    atlas, rects = pack_atlas(mdl.textures, used)
    AH = atlas.shape[0]

    verts, index, cache = [], [], {}
    for tex, tri in tris:
        T = mdl.textures[tex]
        x, y, w, h = rects[tex]
        rect = (x / ATLAS_W, y / AH, w / ATLAS_W, h / AH)
        flags = 0
        if T["flags"] & goldsrc.STUDIO_NF_CHROME:
            flags |= FLAG_CHROME
        if T["flags"] & goldsrc.STUDIO_NF_ADDITIVE:
            flags |= FLAG_ADDITIVE
        if T["name"].lower() in HAND_TEXTURES:
            flags |= FLAG_HANDS
        ids = []
        for vb, vp, nb, vn, s, t in tri:
            key = (tex, vb, float(vp[0]), float(vp[1]), float(vp[2]), nb, float(vn[0]), float(vn[1]), float(vn[2]), s, t)
            k = cache.get(key)
            if k is None:
                p = G[vb] @ np.r_[vp, 1.0]
                n = G[nb][:3, :3] @ np.asarray(vn, float)
                ln = np.linalg.norm(n)
                n = n / ln if ln > 1e-8 else np.array([0.0, 0.0, 1.0])
                # GoldSrc s/t are texels of the source texture; clamp into it (no tiling in an atlas)
                u = min(max(s / T["w"], 0.0), 1.0)
                v = min(max(t / T["h"], 0.0), 1.0)
                uu = rect[0] + u * rect[2]
                vv = rect[1] + v * rect[3]
                k = len(verts)
                verts.append((float(p[0]), float(p[1]), float(p[2]), float(n[0]), float(n[1]), float(n[2]),
                              uu, vv, *rect, vb, 0, 0, 0, 1.0, 0.0, 0.0, 0.0, flags))
                cache[key] = k
            ids.append(k)
        # GoldSrc front faces are clockwise as stored; the mod's PB imports keep the same order
        index.extend(ids)

    clips = []
    for name, parts in clips_spec:
        clips.append(build_clip(mdl, name, parts))
    clips.append({"name": "BindPose", "dur": 0.0, "tracks": []})

    bgra = atlas[..., [2, 1, 0, 3]].tobytes()
    return {"root": ROOT, "bones": pb_bones, "verts": verts, "idx": index, "clips": clips,
            "tw": ATLAS_W, "th": AH, "tex": bgra}, atlas

def build_clip(mdl, name, parts):
    """parts: list of (sequence_name, repeat) played back to back."""
    frames, fps = [], None
    for seqname, rep in parts:
        seq = next((s for s in mdl.seqs if s["name"].lower() == seqname.lower()), None)
        if seq is None:
            raise KeyError("sequence %s not in model" % seqname)
        f = seq["fps"] if seq["fps"] > 0 else 30.0
        fps = fps or f
        n = max(1, seq["frames"])
        for _ in range(rep):
            # resample onto the first part's frame rate so one interval fits the whole clip
            dur = (n - 1) / f if n > 1 else 0.0
            steps = max(1, int(round(dur * fps)) + 1)
            for k in range(steps):
                tf = (k / fps) * f if steps > 1 else 0.0
                frames.append((seq, tf))
    interval = 1.0 / fps
    poses = []
    for seq, tf in frames:
        a = int(math.floor(tf)); b = min(a + 1, max(0, seq["frames"] - 1)); w = tf - a
        pa = mdl.frame_pose(seq, a)
        if w > 1e-4 and b != a:
            pb_ = mdl.frame_pose(seq, b)
            pose = []
            for (ta, qa), (tb, qb) in zip(pa, pb_):
                t = tuple(ta[i] + (tb[i] - ta[i]) * w for i in range(3))
                pose.append((t, slerp(qa, qb, w)))
            pa = pose
        poses.append(pa)
    n = len(poses)
    times = tuple(i * interval for i in range(n))
    dur = (n - 1) * interval
    tracks = []
    for j in range(len(mdl.bones)):
        T = [poses[i][j][0] for i in range(n)]
        R = [normq(poses[i][j][1]) for i in range(n)]
        for i in range(1, n):                       # keep quaternions on one hemisphere for slerp
            if sum(a * b for a, b in zip(R[i - 1], R[i])) < 0:
                R[i] = tuple(-c for c in R[i])
        tracks.append({"bone": j, "flags": 3, "a": dur, "b": 0.0, "c": interval, "ones": (1, 1, 1),
                       "times": times, "T": T, "R": R, "S": []})
    return {"name": name, "dur": dur, "tracks": tracks}

def normq(q):
    l = math.sqrt(sum(c * c for c in q)) or 1.0
    return tuple(c / l for c in q)

def slerp(a, b, t):
    d = sum(x * y for x, y in zip(a, b))
    if d < 0:
        b = tuple(-c for c in b); d = -d
    if d > 0.9995:
        return normq(tuple(x + (y - x) * t for x, y in zip(a, b)))
    th = math.acos(d); s = math.sin(th)
    wa, wb = math.sin((1 - t) * th) / s, math.sin(t * th) / s
    return tuple(wa * x + wb * y for x, y in zip(a, b))

# ---------------------------------------------------------------- audio ------------------------
def read_pba(b):
    assert b[:4] == b"PBA1"
    n, = struct.unpack_from("<I", b, 4); o = 8; out = []
    for _ in range(n):
        nl, sz = struct.unpack_from("<2I", b, o); o += 8
        name = b[o:o + nl].decode("latin1"); o += nl
        out.append((name, b[o:o + sz])); o += sz
    assert o == len(b)
    return out

def write_pba(entries):
    out = bytearray(b"PBA1") + struct.pack("<I", len(entries))
    for name, data in entries:
        nm = name.encode("latin1")
        out += struct.pack("<2I", len(nm), len(data)) + nm + data
    return bytes(out)

def wav16(path):
    """Any PCM wav -> 16-bit mono PCM wav bytes at its own rate."""
    w = wave.open(path)
    ch, sw, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
    raw = w.readframes(n)
    if sw == 1:
        a = (np.frombuffer(raw, np.uint8).astype(np.int16) - 128) << 8
    elif sw == 2:
        a = np.frombuffer(raw, "<i2").astype(np.int16)
    else:
        raise ValueError("unsupported sample width in %s" % path)
    if ch > 1:
        a = a.reshape(-1, ch).mean(axis=1).astype(np.int16)
    bio = io.BytesIO()
    o = wave.open(bio, "wb"); o.setnchannels(1); o.setsampwidth(2); o.setframerate(rate)
    o.writeframes(a.tobytes()); o.close()
    return bio.getvalue()

SHARED_SOUNDS = {"wm_change_rifle.wav", "wm_change_smg.wav", "wm_change_handgun", "wm_change_handgun.wav"}
ROLE_WORDS = [("fire", ("fire", "shot", "shoot")), ("draw", ("change", "draw", "deploy")),
              ("bolt", ("reload", "pump", "bolt", "start", "slide", "cock")),
              ("out", ("remove", "out", "eject")), ("in", ("load", "insert", "_in", "clipin")),
              ("bolt", ("reload", "pump", "bolt", "start", "slide", "cock", "end"))]

def role_of(name, is_melee=False):
    n = name.lower()
    if "attack" in n and not is_melee:
        return "fire"
    for role, words in ROLE_WORDS:
        if any(w in n for w in words):
            return role
    return "bolt"

def find_ci(folder, name):
    low = name.lower()
    for f in os.listdir(folder):
        if f.lower() == low:
            return os.path.join(folder, f)
    print("  missing sound", name)
    return None

def build_audio(orig_entries, sounds, sound_dir):
    out = []
    for name, data in orig_entries:
        if name.lower() in SHARED_SOUNDS:       # used by several weapons: leave it alone
            out.append((name, data)); continue
        role = role_of(name)
        src = sounds.get(role) or sounds.get("bolt") or sounds.get("in")
        path = find_ci(sound_dir, src) if src else None
        if path:
            out.append((name, wav16(path)))
        else:
            out.append((name, data))      # keep the slot's own sound when ours has no match
    return out

# ---------------------------------------------------------------- main -------------------------
def main(cfg_path, src, orig, outdir):
    cfg = json.load(open(cfg_path))
    os.makedirs(outdir, exist_ok=True)
    prev = os.path.join(outdir, "_preview"); os.makedirs(prev, exist_ok=True)
    report = []
    for w in cfg["weapons"]:
        mdl = goldsrc.Model(os.path.join(src, "models", w["mdl"]))
        m, atlas = build_model(mdl, w["clips"], w.get("body"))
        blob = pnr1.write(m)
        assert pnr1.write(pnr1.read(blob)) == blob
        slot = w["slot"]
        open(os.path.join(outdir, "PB_%s_HANDS.bin" % slot), "wb").write(blob)
        Image.fromarray(atlas, "RGBA").save(os.path.join(prev, "%s_atlas.png" % slot))
        a_path = os.path.join(orig, "PB_%s_AUDIO.bin" % slot)
        audio = build_audio(read_pba(open(a_path, "rb").read()), w["sounds"], os.path.join(src, "sound", "weapons"))
        open(os.path.join(outdir, "PB_%s_AUDIO.bin" % slot), "wb").write(write_pba(audio))
        if w.get("stub"):
            import shutil
            for part in ("WEAPON", "ATTACHMENT"):
                shutil.copyfile(os.path.join(orig, "PB_%s_%s.bin" % (w["stub"], part)),
                                os.path.join(outdir, "PB_%s_%s.bin" % (slot, part)))
        report.append({"slot": slot, "weapon": w["name"], "verts": len(m["verts"]), "tris": len(m["idx"]) // 3,
                       "bones": len(m["bones"]), "atlas": "%dx%d" % (m["tw"], m["th"]),
                       "clips": ["%s %.2fs" % (c["name"], c["dur"]) for c in m["clips"]],
                       "sounds": [(n, role_of(n)) for n, _ in audio], "bytes": len(blob)})
        print("ok", slot, w["name"], len(m["verts"]), "verts", m["tw"], "x", m["th"])
    json.dump(report, open(os.path.join(prev, "report.json"), "w"), indent=1)

if __name__ == "__main__":
    main(*sys.argv[1:5])
