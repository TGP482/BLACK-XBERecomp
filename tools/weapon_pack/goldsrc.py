"""GoldSrc (Half-Life / CS 1.6, IDST v10) studio model reader: bones, sequences (decoded animation),
textures (8-bit paletted), and triangle meshes of the default body."""
import math, struct
import numpy as np

STUDIO_NF_CHROME, STUDIO_NF_ADDITIVE, STUDIO_NF_MASKED = 0x02, 0x20, 0x40

def cstr(b):
    return b.split(b"\0", 1)[0].decode("latin1")

def angle_quat(a):
    """GoldSrc AngleQuaternion: a = (roll about X, pitch about Y, yaw about Z), radians -> (x,y,z,w)."""
    sr, cr = math.sin(a[0] * .5), math.cos(a[0] * .5)
    sp, cp = math.sin(a[1] * .5), math.cos(a[1] * .5)
    sy, cy = math.sin(a[2] * .5), math.cos(a[2] * .5)
    return (sr * cp * cy - cr * sp * sy, cr * sp * cy + sr * cp * sy,
            cr * cp * sy - sr * sp * cy, cr * cp * cy + sr * sp * sy)

def quat_mat(q, t):
    x, y, z, w = q
    m = np.eye(4)
    m[:3, :3] = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                 [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                 [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
    m[:3, 3] = t
    return m

class Model:
    def __init__(self, path):
        d = self.d = open(path, "rb").read()
        ident, ver = struct.unpack_from("<4si", d, 0)
        if ident != b"IDST" or ver != 10:
            raise ValueError("%s: not a GoldSrc v10 model" % path)
        (nbones, boneidx, _, _, _, _, nseq, seqidx, _, _, ntex, texidx, _, nskinref, nskinfam,
         skinidx, nbody, bodyidx, natt, attidx) = struct.unpack_from("<20i", d, 140)
        self.bones = []
        for i in range(nbones):
            o = boneidx + i * 112
            name = cstr(d[o:o + 32])
            parent, = struct.unpack_from("<i", d, o + 32)
            value = struct.unpack_from("<6f", d, o + 64)
            scale = struct.unpack_from("<6f", d, o + 88)
            self.bones.append({"name": name, "parent": parent, "value": value, "scale": scale})
        self.textures = []
        for i in range(ntex):
            o = texidx + i * 80
            name = cstr(d[o:o + 64])
            flags, w, h, idx = struct.unpack_from("<4i", d, o + 64)
            pix = np.frombuffer(d, np.uint8, w * h, idx).reshape(h, w)
            pal = np.frombuffer(d, np.uint8, 768, idx + w * h).reshape(256, 3)
            rgba = np.empty((h, w, 4), np.uint8)
            rgba[..., :3] = pal[pix]
            rgba[..., 3] = 255
            if flags & STUDIO_NF_MASKED:
                rgba[..., 3] = np.where(pix == 255, 0, 255)
            self.textures.append({"name": name, "flags": flags, "w": w, "h": h, "rgba": rgba})
        self.skins = [struct.unpack_from("<%dh" % nskinref, d, skinidx) if nskinref else ()]
        self.seqs = []
        for i in range(nseq):
            o = seqidx + i * 176
            label = cstr(d[o:o + 32])
            fps, = struct.unpack_from("<f", d, o + 32)
            nframes, = struct.unpack_from("<i", d, o + 56)
            nblends, animidx = struct.unpack_from("<2i", d, o + 120)
            group, = struct.unpack_from("<i", d, o + 156)
            self.seqs.append({"name": label, "fps": fps, "frames": nframes, "animidx": animidx,
                              "group": group, "index": i})
        self.attachments = []
        for i in range(natt):
            o = attidx + i * 88
            bone, = struct.unpack_from("<i", d, o + 36)
            org = struct.unpack_from("<3f", d, o + 40)
            self.attachments.append((bone, org))
        self.bodyparts = []
        for b in range(nbody):
            o = bodyidx + b * 76
            nmodels, base, modelidx = struct.unpack_from("<3i", d, o + 64)
            self.bodyparts.append({"name": cstr(d[o:o + 64]), "nmodels": nmodels, "modelidx": modelidx})

    # ---- animation -------------------------------------------------------------------------
    def _value(self, p, frame):
        d = self.d
        k = frame
        while True:
            valid, total = d[p], d[p + 1]
            if total == 0:
                return 0
            if total > k:
                break
            k -= total
            p += (valid + 1) * 2
        if valid > k:
            return struct.unpack_from("<h", d, p + (k + 1) * 2)[0]
        return struct.unpack_from("<h", d, p + valid * 2)[0]

    def frame_pose(self, seq, frame):
        """Local (pos, quat) for every bone at an integer frame."""
        if seq["group"] != 0:
            raise ValueError("sequence %s lives in an external group file" % seq["name"])
        out = []
        for j, b in enumerate(self.bones):
            a = seq["animidx"] + j * 12
            offs = struct.unpack_from("<6H", self.d, a)
            v = list(b["value"])
            for c in range(6):
                if offs[c]:
                    v[c] += self._value(a + offs[c], frame) * b["scale"][c]
            out.append((tuple(v[:3]), angle_quat(v[3:])))
        return out

    def default_pose(self):
        return [(tuple(b["value"][:3]), angle_quat(b["value"][3:])) for b in self.bones]

    @staticmethod
    def globals_of(bones, pose):
        G = []
        for j, b in enumerate(bones):
            L = quat_mat(pose[j][1], pose[j][0])
            G.append(L if b["parent"] < 0 else G[b["parent"]] @ L)
        return G

    # ---- geometry --------------------------------------------------------------------------
    def meshes(self, body=None):
        """Yields (texture_index, [ (bone, local_pos, norm_bone, local_norm, s, t) x3 ] ) triangles
        of submodel 0 of every bodypart (or the submodel chosen in body[bodypart_index])."""
        d = self.d
        tris = []
        for bi, bp in enumerate(self.bodyparts):
            sub = (body or {}).get(bi, 0)
            if sub >= bp["nmodels"]:
                continue
            mo = bp["modelidx"] + sub * 112
            nmesh, meshidx, nverts, vinfo, vidx, nnorms, ninfo, nidx = struct.unpack_from("<8i", d, mo + 72)
            vbone = d[vinfo:vinfo + nverts]
            nbone = d[ninfo:ninfo + nnorms]
            verts = np.frombuffer(d, np.float32, nverts * 3, vidx).reshape(nverts, 3)
            norms = np.frombuffer(d, np.float32, nnorms * 3, nidx).reshape(nnorms, 3)
            for k in range(nmesh):
                ntris, triidx, skinref, _, _ = struct.unpack_from("<5i", d, meshidx + k * 20)
                tex = self.skins[0][skinref] if self.skins[0] else skinref
                p = triidx
                while True:
                    n, = struct.unpack_from("<h", d, p); p += 2
                    if n == 0:
                        break
                    fan = n < 0
                    n = abs(n)
                    pts = []
                    for _ in range(n):
                        vi, ni, s, t = struct.unpack_from("<4h", d, p); p += 8
                        pts.append((vbone[vi], verts[vi], nbone[ni], norms[ni], s, t))
                    for j in range(2, n):
                        if fan:
                            tri = (pts[0], pts[j - 1], pts[j])
                        elif j % 2:
                            tri = (pts[j - 1], pts[j - 2], pts[j])
                        else:
                            tri = (pts[j - 2], pts[j - 1], pts[j])
                        tris.append((tex, tri))
        return tris
