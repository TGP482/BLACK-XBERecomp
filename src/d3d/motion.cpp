#include "d3d/motion.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <utility>

#include "core/log.h"
#include "gpu/shaders.h"
#include "kernel/kernel.h"

namespace gpu {

namespace {

// the vertex program's body as the SDK writes it: from its registers to the epilogue
const char* kProgramStart = "    int a0 = 0;\n";
const char* kProgramEnd = "\n    VOut o;\n";
const char* kVOutTail = "    float fogamt : TEXCOORD4;\n";
const char* kMain = "VOut main(";
const char* kPixelMain = "float4 main(VOut i, bool front : SV_IsFrontFace";
const char* kPixelHead = ") : SV_Target {\n";
const char* kPixelReturn = "return outc;";

constexpr uint32_t kViewportOffset = 59;  // c-37
constexpr uint32_t kHeaderData = 4;       // a resource header's address of its memory

const char* kMotionOut = "    float4 mnow : TEXCOORD6;\n    float4 mlast : TEXCOORD7;\n";
const char* kMotionConstants =
    "cbuffer LastConstants : register(b2) { float4 clast[192]; };\n"
    "cbuffer Motion : register(b3) { float4x4 wvpl; float4 mopt; };\n";

// last frame's screen position to clip space, then the jitter
const char* kProgramMotion = R"(    o.mnow = q;
    o.mlast = 0;
    if (mopt.x != 0) {
        precise float4 l = MotionLast(i);
        l.w = l.w == 0 ? 1 : magclamp(l.w);
        o.mlast = float4((l.x * 2 / surf.x - 1) * l.w, (1 - l.y * 2 / surf.y) * l.w, 0, l.w);
    }
    o.pos.xy += mopt.yz * o.pos.w;
)";
const char* kFixedMotion = R"(    o.mnow = cp;
    o.mlast = mopt.x != 0 ? mul(ip, wvpl) : 0;
    o.pos.xy += mopt.yz * o.pos.w;
)";
// uv to where the pixel was last frame
const char* kMotionOf = R"(float2 MotionOf(VOut i) {
    if (i.mlast.w <= 0 || i.mnow.w <= 0) return 32768;
    float2 now = i.mnow.xy / i.mnow.w;
    float2 last = i.mlast.xy / i.mlast.w;
    return clamp((last - now) * float2(0.5, -0.5), -2, 2);
}
)";

bool InsertAfter(std::string& s, const char* at, const char* text) {
    size_t p = s.find(at);
    if (p == std::string::npos) return false;
    s.insert(p + std::strlen(at), text);
    return true;
}

bool InsertBefore(std::string& s, const char* at, const std::string& text) {
    size_t p = s.find(at);
    if (p == std::string::npos) return false;
    s.insert(p, text);
    return true;
}

// c[n] reads to clast[n]
std::string LastBank(std::string body) {
    for (size_t p = body.find("c["); p != std::string::npos; p = body.find("c[", p + 2)) {
        bool word = p > 0 && (std::isalnum(uint8_t(body[p - 1])) || body[p - 1] == '_');
        if (word) continue;
        body.replace(p, 1, "clast");
        p += 4;
    }
    return body;
}

float Gap(const uint8_t* a, const uint8_t* b, uint32_t size, float limit) {
    float sum = 0;
    for (uint32_t i = 0; i + 4 <= size && sum < limit; i += 4) {
        float x;
        float y;
        std::memcpy(&x, a + i, 4);
        std::memcpy(&y, b + i, 4);
        sum += std::fabs(x - y);
    }
    return sum;
}

}  // namespace

bool ScenePass::Begin(uint32_t rt_data, const TargetBase& target, uint64_t presents, uint32_t phases) {
    bool keep = begun + 1 == presents && flushed != begun;
    open = true;
    rt = rt_data;
    has_camera = false;
    begun = presents;
    uint32_t i = jitters++ % phases + 1;
    jitter[0] = Halton(i, 2) - 0.5f;
    jitter[1] = Halton(i, 3) - 0.5f;
    share[0] = jitter[0] / float(target.w);
    share[1] = jitter[1] / float(target.h);
    return keep;
}

void ScenePass::Camera(uint32_t count, const uint8_t* rects) {
    if (count != kCameraRects || !rects || !open) return;
    std::memcpy(&camera, rects, sizeof(camera));
    has_camera = Perspective(camera.proj);
}

void ScenePass::End() {
    open = false;
    last = camera;
    has_last = has_camera;
}

void ScenePass::DepthCopied(const TargetBase& copy, uint64_t presents) {
    std::erase(depth_copies, copy.data);
    if (begun == presents) depth_copies.push_back(copy.data);
}

void ScenePass::FollowDepth(const TargetBase* depth, float* vsc) const {
    if (!depth || std::ranges::find(depth_copies, depth->data) == depth_copies.end()) return;
    float* offset = vsc + kViewportOffset * 4;
    offset[0] += share[0] * float(depth->gw);
    offset[1] += share[1] * float(depth->gh);
}

void MotionStats::Resolved() {
    constexpr uint64_t kMotionLogEvery = 1000;
    if (++resolves % kMotionLogEvery) return;
    LOGR("taa: %.3f ms a frame matching motion draws, %.0f draws, %.0f matched, %llu of %llu passes kept",
         ms / kMotionLogEvery, double(draws) / kMotionLogEvery, double(matched) / kMotionLogEvery, kept,
         kMotionLogEvery);
    *this = {.resolves = resolves};
}

void MultiplyMatrix(const float a[16], const float b[16], float out[16]) {
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            float v = 0;
            for (int k = 0; k < 4; k++) v += a[r * 4 + k] * b[k * 4 + c];
            out[r * 4 + c] = v;
        }
    }
}

// Gauss Jordan with partial pivoting
bool InvertMatrix(const float m[16], float out[16]) {
    double a[4][8];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            a[r][c] = m[r * 4 + c];
            a[r][c + 4] = r == c ? 1 : 0;
        }
    }
    for (int c = 0; c < 4; c++) {
        int pivot = c;
        for (int r = c + 1; r < 4; r++) {
            if (std::fabs(a[r][c]) > std::fabs(a[pivot][c])) pivot = r;
        }
        if (std::fabs(a[pivot][c]) < 1e-12) return false;
        std::swap(a[c], a[pivot]);
        double inv = 1 / a[c][c];
        for (double& v : a[c]) v *= inv;
        for (int r = 0; r < 4; r++) {
            if (r == c) continue;
            double f = a[r][c];
            for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k];
        }
    }
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) out[r * 4 + c] = float(a[r][c + 4]);
    }
    return true;
}

float Halton(uint32_t i, uint32_t base) {
    float f = 1;
    float r = 0;
    while (i) {
        f /= float(base);
        r += f * float(i % base);
        i /= base;
    }
    return r;
}

bool Perspective(const float p[16]) { return p[11] == 1.0f && p[15] == 0.0f && p[0] != 0 && p[5] != 0; }

// view space through the inverse view to the world, then last frame's view and projection
void FillTaaConstants(const MotionCamera& now, const MotionCamera& last, const Viewport& v, TaaConstants& c) {
    const float* p = now.proj;
    float range = v.max_z - v.min_z;
    const float proj[4] = {1 / p[0], 1 / p[5], p[8], p[9]};
    const float zp[4] = {p[14] * range, v.min_z + p[10] * range, 0, 0};
    std::memcpy(c.proj, proj, sizeof(proj));
    std::memcpy(c.zp, zp, sizeof(zp));
    float world[16];
    float moved[16];
    if (!InvertMatrix(now.view, world)) std::memcpy(world, now.view, sizeof(world));
    MultiplyMatrix(world, last.view, moved);
    MultiplyMatrix(moved, last.proj, c.back);
}

// s holds the render thread's copies of the title's headers, which move: the memory they name does not
uint64_t DrawSignature(const State& s, uint64_t vkey, uint32_t prim, uint32_t start, uint32_t count) {
    auto memory = [](uint32_t header) { return header ? kernel::R32(header + kHeaderData) : 0; };
    const uint32_t draw[5] = {prim, start, count, s.index_data, memory(s.textures[0])};
    uint64_t h = Hash(draw, sizeof(draw), vkey);
    for (const State::Stream& st : s.streams) {
        const uint32_t stream[3] = {memory(st.vb), st.stride, st.offset};
        if (st.vb) h = Hash(stream, sizeof(stream), h);
    }
    return h;
}

// MotionLast runs the program again over last frame's constants
std::string MotionVertexHlsl(std::string s, bool program) {
    InsertAfter(s, kVOutTail, kMotionOut);
    InsertBefore(s, kMain, kMotionConstants);
    if (!program) {
        InsertAfter(s, "    o.pos = cp;\n", kFixedMotion);
        return s;
    }
    size_t begin = s.find(kProgramStart);
    size_t end = s.find(kProgramEnd);
    if (begin == std::string::npos || end == std::string::npos || end < begin) return s;
    std::string body = LastBank(s.substr(begin, end - begin));
    std::string last = "float4 MotionLast(VIn i) {\n" + body + "    return oPos;\n}\n";
    InsertBefore(s, kMain, last);
    InsertAfter(s, "    o.pos = q;\n", kProgramMotion);
    return s;
}

// the motion beside the colour, its alpha choosing it for a blended draw
std::string MotionPixelHlsl(std::string s) {
    InsertAfter(s, kVOutTail, kMotionOut);
    InsertBefore(s, kPixelMain, kMotionOf);
    size_t head = s.find(kPixelHead, s.find(kPixelMain));
    if (head == std::string::npos) return s;
    s.replace(head, std::strlen(kPixelHead),
              ", out float4 motion_out : SV_Target1) : SV_Target0 {\n    motion_out = float4(MotionOf(i), 0, 1);\n");
    const std::string set_alpha = "motion_out.a = outc.a >= 0.5 ? 1 : 0;\n    ";
    for (size_t p = s.find(kPixelReturn); p != std::string::npos; p = s.find(kPixelReturn, p + set_alpha.size() + 1)) {
        s.insert(p, set_alpha);
    }
    return s;
}

void MotionHistory::Begin(bool keep) {
    now_ ^= 1;
    for (int i = 0; i < (keep ? 1 : 2); i++) {
        Frame& f = frames_[now_ ^ i];
        f.draws.clear();
        f.bytes.clear();
        f.chains.clear();
    }
}

const MotionHistory::Draw* MotionHistory::Match(uint64_t signature, const uint8_t* now, uint32_t size,
                                                Upload upload) {
    Frame& f = frames_[now_];
    uint32_t index = uint32_t(f.draws.size());
    auto [mine, fresh] = f.chains.try_emplace(signature, Chain{index, index, 0});
    if (!fresh) f.draws[mine->second.last].next = index;
    mine->second.last = index;
    uint32_t nth = mine->second.count++;
    f.draws.push_back({uint32_t(f.bytes.size()), size, upload});
    f.bytes.insert(f.bytes.end(), now, now + size);

    Frame& last = frames_[now_ ^ 1];
    auto it = last.chains.find(signature);
    if (it == last.chains.end()) return nullptr;
    const Chain& c = it->second;
    Draw* best = nullptr;
    float best_gap = INFINITY;
    auto consider = [&](Draw& d) {
        if (d.taken || d.size != size) return;
        // alone in its chain it needs no compare
        float gap = c.count == 1 ? 0 : Gap(now, last.bytes.data() + d.at, size, best_gap);
        if (gap >= best_gap) return;
        best_gap = gap;
        best = &d;
    };
    // draws mostly keep their order: the same place first, its near match cuts the others short
    uint32_t same = c.first;
    for (uint32_t k = 0; k < nth && same != UINT32_MAX; k++) same = last.draws[same].next;
    if (same != UINT32_MAX) consider(last.draws[same]);
    for (uint32_t i = c.first; i != UINT32_MAX; i = last.draws[i].next) {
        if (i != same) consider(last.draws[i]);
    }
    if (!best) return nullptr;
    best->taken = true;
    return best;
}

}  // namespace gpu
