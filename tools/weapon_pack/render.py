"""Pose a PNR1 model the way the mod's LocalPose/GlobalPose/Skin do and draw it to a PNG
(flat-shaded, atlas-coloured triangles, depth-sorted) for a visual check.
usage: python3 -I render.py MODEL.bin CLIP FRACTION OUT.png [hands_cut]"""
import sys, os, math
import numpy as np
from PIL import Image, ImageDraw
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pnr1

def q2m(x, y, z, w):
    return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)], [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)], [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])
M = lambda a: np.vstack([np.array(a, float).reshape(3, 4), [0, 0, 0, 1]])

def pose(m, clip, frac):
    L = [M(A) for p, A, B in m["bones"]]
    c = next((c for c in m["clips"] if c["name"].lower().endswith(clip.lower())), None)
    if c:
        for t in c["tracks"]:
            n = len(t["times"]); i = min(n - 1, int(round(frac * (n - 1))))
            X = np.eye(4)
            if t["flags"] & 2 and t["R"]: X[:3, :3] = q2m(*t["R"][0 if t["flags"] & 32 else i])
            X[:3, 3] = (t["T"][0 if t["flags"] & 16 else i]) if (t["flags"] & 1 and t["T"]) else L[t["bone"]][:3, 3]
            L[t["bone"]] = X
    G = []
    for j, (p, A, B) in enumerate(m["bones"]):
        G.append(L[j] if p < 0 else G[p] @ L[j])
    return [G[j] @ M(m["bones"][j][2]) for j in range(len(G))]

def render(path, clip, frac, out, cut=True):
    m = pnr1.read(open(path, "rb").read())
    S = pose(m, clip, frac); R = M(m["root"])
    V = np.array([v[:3] for v in m["verts"]]); UV = np.array([v[6:8] for v in m["verts"]])
    bones = np.array([v[12:16] for v in m["verts"]], int); wts = np.array([v[16:20] for v in m["verts"]])
    fl = np.array([v[20] for v in m["verts"]])
    P = np.zeros((len(V), 3))
    for k in range(4):
        Mk = np.stack([S[b] for b in bones[:, k]])
        P += wts[:, k:k+1] * (np.einsum("nij,nj->ni", Mk[:, :3, :3], V) + Mk[:, :3, 3])
    P = P @ R[:3, :3].T + R[:3, 3]
    tex = np.frombuffer(m["tex"], np.uint8).reshape(m["th"], m["tw"], 4)[..., [2, 1, 0, 3]]
    Wd, Ht = 640, 360; f = Wd / (2 * math.tan(math.radians(74) / 2))
    img = Image.new("RGB", (Wd, Ht), (90, 110, 130)); d = ImageDraw.Draw(img)
    I = np.array(m["idx"]).reshape(-1, 3)
    z = P[I][:, :, 2].mean(1)
    for t in np.argsort(-z):
        tri = I[t]; pts = P[tri]
        if (pts[:, 2] < 0.02).any(): continue
        if cut and (fl[tri[0]] & 512) and pts[:, 2].mean() < .1016: continue
        uv = UV[tri].mean(0); px = tex[min(m["th"]-1, int(uv[1]*m["th"])), min(m["tw"]-1, int(uv[0]*m["tw"]))]
        if px[3] < 100: continue
        n = np.cross(pts[1]-pts[0], pts[2]-pts[0]); ln = np.linalg.norm(n) or 1
        shade = 0.55 + 0.45 * abs(n[2] / ln)
        xy = [(Wd/2 + f*p[0]/p[2], Ht/2 - f*p[1]/p[2]) for p in pts]
        d.polygon(xy, fill=tuple(int(c*shade) for c in px[:3]))
    img.save(out)
    return P

if __name__ == "__main__":
    render(sys.argv[1], sys.argv[2], float(sys.argv[3]), sys.argv[4])
