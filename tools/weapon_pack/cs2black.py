"""Convert CS 1.6 view models (v_*.mdl) and their sounds into weapon packs for the BLACK XBE Recomp
(mods/weapons/<id>/: model.pnr, weapon.txt, the sounds as 16-bit wav).

usage: python3 -I cs2black.py CONFIG.json CS_FOLDER OUT_FOLDER
CS_FOLDER holds models/ and sound/weapons/ as a CS 1.6 weapon pack ships them.
"""
import json, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import goldsrc, pnr1
import cs2pb  # build_model, build_clip, wav16, find_ci

def seq_events(mdl, seq):
    """(frame, sound file) of a sequence's client sound events (5004)."""
    d = mdl.d
    o = seqidx = None
    out = []
    # the sequence's descriptor: events at +48 (count) and +52 (offset)
    base = struct.unpack_from("<i", d, 164 + 4)[0] + seq["index"] * 176
    nev, evi = struct.unpack_from("<2i", d, base + 48)
    for k in range(nev):
        e = evi + k * 76
        frame, event, _ = struct.unpack_from("<3i", d, e)
        opt = d[e + 12:e + 76].split(b"\0")[0].decode("latin1").strip()
        if event == 5004 and opt:
            out.append((frame, opt.replace("\\", "/").split("/")[-1]))
    return out

def clip_events(mdl, name, parts):
    """sound events of a clip made of parts, in seconds from its start (as build_clip lays the parts out)"""
    out, t0, fps = [], 0.0, None
    for seqname, rep in parts:
        seq = next(s for s in mdl.seqs if s["name"].lower() == seqname.lower())
        f = seq["fps"] if seq["fps"] > 0 else 30.0
        fps = fps or f
        n = max(1, seq["frames"])
        dur = (n - 1) / f if n > 1 else 0.0
        steps = max(1, int(round(dur * fps)) + 1)
        for _ in range(rep):
            for frame, snd in seq_events(mdl, seq):
                out.append((t0 + frame / f, snd))
            t0 += steps / fps
    return out

def main(cfg_path, src, outdir):
    cfg = json.load(open(cfg_path))
    sound_dir = os.path.join(src, "sound", "weapons")
    os.makedirs(outdir, exist_ok=True)
    for w in cfg["weapons"]:
        mdl = goldsrc.Model(os.path.join(src, "models", w["mdl"]))
        m, atlas = cs2pb.build_model(mdl, w["clips"], w.get("body"))
        blob = pnr1.write(m)
        assert pnr1.write(pnr1.read(blob)) == blob
        d = os.path.join(outdir, w["id"])
        os.makedirs(d, exist_ok=True)
        open(os.path.join(d, "model.pnr"), "wb").write(blob)
        wanted = {w["fire"]}
        events = []
        for name, parts in w["clips"]:
            for t, snd in clip_events(mdl, name, parts):
                events.append((name, t, snd))
                wanted.add(snd)
        kept = set()
        for snd in sorted(wanted):
            path = cs2pb.find_ci(sound_dir, snd)
            if path:
                open(os.path.join(d, os.path.basename(path)), "wb").write(cs2pb.wav16(path))
                kept.add(snd.lower())
        with open(os.path.join(d, "weapon.txt"), "w", newline="\n") as f:
            f.write("# %s, from %s\n" % (w["name"], w["mdl"]))
            f.write("name = %s\n" % w["name"])
            f.write("fire = %s\n" % (cs2pb.find_ci(sound_dir, w["fire"]) and os.path.basename(cs2pb.find_ci(sound_dir, w["fire"])) or ""))
            f.write("fire_volume = %s\n" % w.get("fire_volume", 1.0))
            f.write("hide_when_aiming = %d\n" % (1 if w.get("scoped") else 0))
            # a weapon of its own: times the damage and rate of the game weapon in hand, its own rounds
            f.write("damage = %s\n" % w.get("damage", 1.0))
            f.write("fire_rate = %s\n" % w.get("fire_rate", 1.0))
            f.write("magazine = %d\n" % w.get("magazine", 0))
            f.write("reserve = %d\n" % w.get("reserve", 0))
            for name, t, snd in sorted(events, key=lambda e: (e[0], e[1])):
                if snd.lower() in kept:
                    real = os.path.basename(cs2pb.find_ci(sound_dir, snd))
                    f.write("event = %s %.3f %s\n" % (name, t, real))
        print("ok", w["id"], len(m["verts"]), "verts", "%dx%d" % (m["tw"], m["th"]), len(events), "sound events")

if __name__ == "__main__":
    main(*sys.argv[1:4])
