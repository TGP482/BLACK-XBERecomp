// Weapon packs: see weapon_pack.h
#include "common/weapon_pack.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "app/app.h"
#include "core/log.h"

namespace weapons {

namespace fs = std::filesystem;

namespace {

// a bounds-checked reader over a file
struct Reader {
    const std::vector<uint8_t>& b;
    size_t o = 0;
    bool bad = false;
    bool Need(size_t n) {
        if (bad || o + n > b.size()) bad = true;
        return !bad;
    }
    uint32_t U32() {
        if (!Need(4)) return 0;
        uint32_t v;
        std::memcpy(&v, &b[o], 4);
        o += 4;
        return v;
    }
    float F32() {
        if (!Need(4)) return 0;
        float v;
        std::memcpy(&v, &b[o], 4);
        o += 4;
        return v;
    }
    void Floats(float* out, size_t n) {
        if (!Need(n * 4)) return;
        std::memcpy(out, &b[o], n * 4);
        o += n * 4;
    }
    void FloatVec(std::vector<float>& out, size_t per) {
        uint32_t n = U32();
        if (bad || n > 100000) {
            bad = true;
            return;
        }
        out.resize(size_t(n) * per);
        Floats(out.data(), out.size());
    }
};

bool Finite(float v) { return std::isfinite(v) && std::fabs(v) <= 100000.0f; }

// "chara/x/Attack.i3a" -> "Attack"
std::string BaseName(std::string s) {
    size_t slash = s.find_last_of("/\\");
    if (slash != std::string::npos) s = s.substr(slash + 1);
    size_t dot = s.find('.');
    if (dot != std::string::npos) s = s.substr(0, dot);
    return s;
}

bool SameName(const std::string& a, const char* b) {
    size_t n = std::strlen(b);
    if (a.size() != n) return false;
    for (size_t i = 0; i < n; i++)
        if (std::tolower(uint8_t(a[i])) != std::tolower(uint8_t(b[i]))) return false;
    return true;
}

void Mul(const float* a, const float* b, float* o) {  // 3x4 rows, the fourth row 0 0 0 1
    float r[12];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 4; j++) {
            r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + (j == 3 ? a[i * 4 + 3] : 0);
        }
    }
    std::memcpy(o, r, sizeof r);
}

void QuatMatrix(const float* q, const float* t, const float* s, float* m) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float r[9] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),
                  2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                  2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y)};
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) m[i * 4 + j] = r[i * 3 + j] * s[j];
        m[i * 4 + 3] = t[i];
    }
}

void Slerp(const float* a, const float* b, float f, float* o) {
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    float sign = d < 0 ? -1.0f : 1.0f;
    d *= sign;
    float wa = 1 - f, wb = f * sign;
    if (d < 0.9995f) {
        float th = std::acos(std::min(d, 1.0f));
        float sn = std::sin(th);
        wa = std::sin((1 - f) * th) / sn;
        wb = std::sin(f * th) / sn * sign;
    }
    float l = 0;
    for (int i = 0; i < 4; i++) {
        o[i] = a[i] * wa + b[i] * wb;
        l += o[i] * o[i];
    }
    l = l > 0 ? 1 / std::sqrt(l) : 1;
    for (int i = 0; i < 4; i++) o[i] *= l;
}

std::vector<uint8_t> ReadFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

std::string Trim(std::string s) {
    while (!s.empty() && std::isspace(uint8_t(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(uint8_t(s[i]))) i++;
    return s.substr(i);
}

std::atomic<uint64_t> g_next_model{1};

}  // namespace

const Clip* Model::Find(const char* name) const {
    for (const Clip& c : clips)
        if (SameName(c.name, name)) return &c;
    return nullptr;
}

bool ParseModel(const std::vector<uint8_t>& file, Model& m, std::string& error) {
    Reader r{file};
    if (file.size() < 40 || std::memcmp(file.data(), "PNR1", 4) != 0) {
        error = "not a PNR1 model";
        return false;
    }
    r.o = 4;
    if (r.U32() != 1 || r.U32() != file.size()) {
        error = "unsupported version or wrong size";
        return false;
    }
    uint32_t nb = r.U32(), nv = r.U32(), ni = r.U32(), nc = r.U32();
    m.tex_w = r.U32();
    m.tex_h = r.U32();
    uint32_t geometry_end = r.U32();
    if (!nb || nb > 256 || !nv || nv > 1000000 || !ni || ni > 3000000 || ni % 3 || nc > 1024 || !m.tex_w ||
        m.tex_w > 8192 || !m.tex_h || m.tex_h > 8192) {
        error = "counts out of range";
        return false;
    }
    r.Floats(m.root, 12);
    m.bones.resize(nb);
    for (uint32_t i = 0; i < nb; i++) {
        Bone& b = m.bones[i];
        b.parent = int32_t(r.U32());
        r.Floats(b.local, 12);
        r.Floats(b.inverse_bind, 12);
        if (b.parent < -1 || b.parent >= int32_t(i)) r.bad = true;
    }
    if (!r.Need(size_t(nv) * sizeof(Vertex))) {
        error = "truncated vertices";
        return false;
    }
    static_assert(sizeof(Vertex) == 84);
    m.verts.resize(nv);
    std::memcpy(m.verts.data(), &file[r.o], size_t(nv) * sizeof(Vertex));
    r.o += size_t(nv) * sizeof(Vertex);
    for (Vertex& v : m.verts) {
        for (int k = 0; k < 4; k++) {
            if (v.bone[k] >= nb) v.bone[k] = 0, v.weight[k] = 0;
        }
        for (float f : v.pos)
            if (!Finite(f)) r.bad = true;
    }
    if (!r.Need(size_t(ni) * 4)) {
        error = "truncated indices";
        return false;
    }
    m.indices.resize(ni);
    std::memcpy(m.indices.data(), &file[r.o], size_t(ni) * 4);
    r.o += size_t(ni) * 4;
    for (uint32_t i : m.indices)
        if (i >= nv) r.bad = true;
    m.clips.resize(nc);
    for (Clip& c : m.clips) {
        uint32_t nt = r.U32();
        c.duration = r.F32();
        uint32_t nl = r.U32();
        if (nt > nb || nl > 4096 || !r.Need(nl)) {
            r.bad = true;
            break;
        }
        c.name = BaseName(std::string(reinterpret_cast<const char*>(&file[r.o]), nl));
        r.o += nl;
        c.tracks.resize(nt);
        for (Track& t : c.tracks) {
            t.bone = r.U32();
            t.flags = r.U32();
            r.F32();  // the clip's length again
            r.F32();  // 0
            t.interval = r.F32();
            r.U32(), r.U32(), r.U32();  // linear interpolation
            r.FloatVec(t.times, 1);
            r.FloatVec(t.t, 3);
            r.FloatVec(t.r, 4);
            r.FloatVec(t.s, 3);
            if (t.bone >= nb || t.times.empty()) r.bad = true;
        }
        if (r.bad) break;
    }
    if (r.bad || r.o != geometry_end) {
        error = "malformed clips";
        return false;
    }
    size_t tex = size_t(m.tex_w) * m.tex_h * 4;
    if (file.size() - r.o != tex) {
        error = "texture size does not match";
        return false;
    }
    m.bgra.assign(file.begin() + r.o, file.end());
    m.id = g_next_model++;
    return true;
}

bool ParseWav(const std::vector<uint8_t>& f, Sound& out) {
    if (f.size() < 12 || std::memcmp(f.data(), "RIFF", 4) || std::memcmp(f.data() + 8, "WAVE", 4)) return false;
    size_t o = 12;
    uint16_t format = 0, bits = 0;
    while (o + 8 <= f.size()) {
        uint32_t size;
        std::memcpy(&size, &f[o + 4], 4);
        const uint8_t* body = &f[o + 8];
        if (o + 8 + size > f.size()) size = uint32_t(f.size() - o - 8);
        if (!std::memcmp(&f[o], "fmt ", 4) && size >= 16) {
            std::memcpy(&format, body, 2);
            std::memcpy(&out.channels, body + 2, 2);
            std::memcpy(&out.rate, body + 4, 4);
            std::memcpy(&bits, body + 14, 2);
        } else if (!std::memcmp(&f[o], "data", 4)) {
            if (format != 1 || (bits != 8 && bits != 16) || !out.channels || out.channels > 2) return false;
            if (bits == 16) {
                out.pcm.resize(size / 2);
                std::memcpy(out.pcm.data(), body, out.pcm.size() * 2);
            } else {
                out.pcm.resize(size);
                for (uint32_t i = 0; i < size; i++) out.pcm[i] = int16_t((int(body[i]) - 128) << 8);
            }
            return !out.pcm.empty();
        }
        o += 8 + size + (size & 1);
    }
    return false;
}

const Sound* Weapon::FindSound(const std::string& file) const {
    for (auto& [n, s] : sounds)
        if (SameName(n, file.c_str())) return &s;
    return nullptr;
}

static std::shared_ptr<Weapon> LoadWeapon(const fs::path& dir) {
    auto w = std::make_shared<Weapon>();
    w->id = dir.filename().string();
    w->name = w->id;
    auto model = std::make_shared<Model>();
    std::string error;
    if (!ParseModel(ReadFile(dir / "model.pnr"), *model, error)) {
        LOGE("weapons: %s: model.pnr: %s", w->id.c_str(), error.c_str());
        return nullptr;
    }
    w->model = model;
    std::ifstream cfg(dir / "weapon.txt");
    for (std::string line; std::getline(cfg, line);) {
        line = Trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
        if (key == "name") {
            w->name = value;
        } else if (key == "fire") {
            w->fire_sound = value;
        } else if (key == "fire_volume") {
            w->fire_volume = std::strtof(value.c_str(), nullptr);
        } else if (key == "hide_when_aiming") {
            w->hide_when_aiming = value == "1";
        } else if (key == "damage") {
            w->damage = std::clamp(std::strtof(value.c_str(), nullptr), 0.05f, 100.0f);
        } else if (key == "fire_rate") {
            w->fire_rate = std::clamp(std::strtof(value.c_str(), nullptr), 0.1f, 10.0f);
        } else if (key == "magazine") {
            w->magazine = uint32_t(std::min(std::strtoul(value.c_str(), nullptr, 10), 999ul));
        } else if (key == "reserve") {
            w->reserve = uint32_t(std::min(std::strtoul(value.c_str(), nullptr, 10), 9999ul));
        } else if (key == "event") {  // event = Clip time file.wav
            std::stringstream ss(value);
            Event e;
            if (ss >> e.clip >> e.time >> e.sound) w->events.push_back(e);
        }
    }
    std::error_code ec;
    for (auto& entry : fs::directory_iterator(dir, ec)) {
        std::string ext = entry.path().extension().string();
        for (char& c : ext) c = char(std::tolower(uint8_t(c)));
        if (ext != ".wav") continue;
        Sound s;
        if (ParseWav(ReadFile(entry.path()), s)) w->sounds.emplace_back(entry.path().filename().string(), std::move(s));
        else LOGE("weapons: %s: %s is not a PCM wav", w->id.c_str(), entry.path().filename().string().c_str());
    }
    LOGR("weapons: %s (%s), %zu bones, %zu vertices, %zu clips, %zu sounds; damage %.2f, rate %.2f, %u + %u rounds",
         w->id.c_str(), w->name.c_str(), model->bones.size(), model->verts.size(), model->clips.size(),
         w->sounds.size(), w->damage, w->fire_rate, w->magazine, w->reserve);
    return w;
}

const std::vector<std::shared_ptr<Weapon>>& All() {
    static const std::vector<std::shared_ptr<Weapon>> all = [] {
        std::vector<std::shared_ptr<Weapon>> list;
        fs::path root = app::ExeDir() / "mods" / "weapons";
        std::error_code ec;
        std::vector<fs::path> dirs;
        for (auto& entry : fs::directory_iterator(root, ec))
            if (entry.is_directory(ec) && fs::exists(entry.path() / "model.pnr", ec)) dirs.push_back(entry.path());
        std::sort(dirs.begin(), dirs.end());
        for (const fs::path& d : dirs)
            if (auto w = LoadWeapon(d)) list.push_back(std::move(w));
        LOGR("weapons: %zu weapons in %s", list.size(), root.string().c_str());
        return list;
    }();
    return all;
}

void PoseClip(const Model& m, const Clip* clip, float time, Pose& out) {
    size_t nb = m.bones.size();
    std::vector<float> local(nb * 12);
    for (size_t i = 0; i < nb; i++) std::memcpy(&local[i * 12], m.bones[i].local, 48);
    if (clip) {
        time = std::clamp(time, 0.0f, clip->duration);
        for (const Track& t : clip->tracks) {
            size_t n = t.times.size();
            size_t a = 0, b = 0;
            float f = 0;
            if (n > 1) {
                if (!(t.flags & 8) && t.interval > 0) {
                    float k = time / t.interval;
                    a = std::min(size_t(k), n - 1);
                    f = k - float(a);
                } else {
                    a = size_t(std::upper_bound(t.times.begin(), t.times.end(), time) - t.times.begin());
                    a = a ? a - 1 : 0;
                    if (a + 1 < n && t.times[a + 1] > t.times[a]) f = (time - t.times[a]) / (t.times[a + 1] - t.times[a]);
                }
                b = std::min(a + 1, n - 1);
                f = std::clamp(f, 0.0f, 1.0f);
            }
            float* L = &local[size_t(t.bone) * 12];
            float tr[3] = {L[3], L[7], L[11]};
            if ((t.flags & 1) && !t.t.empty()) {
                size_t ia = (t.flags & 16) ? 0 : a, ib = (t.flags & 16) ? 0 : b;
                for (int i = 0; i < 3; i++) tr[i] = t.t[ia * 3 + i] + (t.t[ib * 3 + i] - t.t[ia * 3 + i]) * f;
            }
            float q[4] = {0, 0, 0, 1};
            if ((t.flags & 2) && !t.r.empty()) {
                size_t ia = (t.flags & 32) ? 0 : a, ib = (t.flags & 32) ? 0 : b;
                Slerp(&t.r[ia * 4], &t.r[ib * 4], f, q);
            }
            float sc[3] = {1, 1, 1};
            if ((t.flags & 4) && !t.s.empty()) {
                size_t ia = (t.flags & 64) ? 0 : a, ib = (t.flags & 64) ? 0 : b;
                for (int i = 0; i < 3; i++) sc[i] = t.s[ia * 3 + i] + (t.s[ib * 3 + i] - t.s[ia * 3 + i]) * f;
            }
            QuatMatrix(q, tr, sc, L);
        }
    }
    std::vector<float> global(nb * 12);
    out.global.resize(nb * 12);
    for (size_t i = 0; i < nb; i++) {
        int p = m.bones[i].parent;
        if (p < 0) std::memcpy(&global[i * 12], &local[i * 12], 48);
        else Mul(&global[size_t(p) * 12], &local[i * 12], &global[i * 12]);
        Mul(&global[i * 12], m.bones[i].inverse_bind, &out.global[i * 12]);
    }
}

void Skin(const Model& m, const Pose& pose, bool mirror, std::vector<DrawVertex>& out) {
    out.resize(m.verts.size());
    float root[12];
    std::memcpy(root, m.root, sizeof root);
    if (mirror)
        for (int j = 0; j < 4; j++) root[j] = -root[j];
    // the root's rotation for normals, its scale taken out
    float rs = std::sqrt(root[0] * root[0] + root[4] * root[4] + root[8] * root[8]);
    rs = rs > 0 ? 1 / rs : 1;
    for (size_t i = 0; i < m.verts.size(); i++) {
        const Vertex& v = m.verts[i];
        float p[3] = {}, n[3] = {};
        for (int k = 0; k < 4; k++) {
            float w = v.weight[k];
            if (w <= 0) continue;
            const float* M = &pose.global[size_t(v.bone[k]) * 12];
            for (int r = 0; r < 3; r++) {
                p[r] += w * (M[r * 4] * v.pos[0] + M[r * 4 + 1] * v.pos[1] + M[r * 4 + 2] * v.pos[2] + M[r * 4 + 3]);
                n[r] += w * (M[r * 4] * v.nrm[0] + M[r * 4 + 1] * v.nrm[1] + M[r * 4 + 2] * v.nrm[2]);
            }
        }
        DrawVertex& d = out[i];
        for (int r = 0; r < 3; r++) {
            d.pos[r] = root[r * 4] * p[0] + root[r * 4 + 1] * p[1] + root[r * 4 + 2] * p[2] + root[r * 4 + 3];
            d.nrm[r] = (root[r * 4] * n[0] + root[r * 4 + 1] * n[1] + root[r * 4 + 2] * n[2]) * rs;
        }
        std::memcpy(d.uv, v.uv, sizeof d.uv);
        std::memcpy(d.rect, v.rect, sizeof d.rect);
        d.flags = v.flags;
    }
}

namespace {
std::mutex g_frames_lock;
std::map<uint64_t, std::shared_ptr<Frame>> g_frames;
uint64_t g_next_frame = 1;
}  // namespace

uint64_t Submit(Frame frame) {
    std::lock_guard<std::mutex> lock(g_frames_lock);
    uint64_t id = g_next_frame++;
    g_frames[id] = std::make_shared<Frame>(std::move(frame));
    // frames the renderer never took (a device lost, another renderer) do not pile up
    while (g_frames.size() > 8) g_frames.erase(g_frames.begin());
    return id;
}

std::shared_ptr<Frame> Take(uint64_t id) {
    std::lock_guard<std::mutex> lock(g_frames_lock);
    auto it = g_frames.find(id);
    if (it == g_frames.end()) return nullptr;
    auto f = it->second;
    g_frames.erase(it);
    return f;
}

}  // namespace weapons
