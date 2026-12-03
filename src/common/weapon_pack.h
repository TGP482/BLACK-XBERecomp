// Weapon packs: first person weapon models (PNR1), their clips and sounds, loaded from mods/weapons beside the
// executable. The game thread poses a model and hands the skinned vertices to the renderer through a frame queue.
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace weapons {

// PNR1, the layout pb::ParseModel of the BLACK Android mod reads (see tools/pnr1.py)
struct Track {
    uint32_t bone = 0;
    uint32_t flags = 0;  // 1 translation, 2 rotation, 4 scale, 16/32/64 that channel holds one key
    float interval = 0;  // between keys when they are evenly spaced
    std::vector<float> times;
    std::vector<float> t;  // 3 a key
    std::vector<float> r;  // 4 a key, x y z w
    std::vector<float> s;  // 3 a key
};

struct Clip {
    std::string name;  // without its folders and extension, as the mod matches clips
    float duration = 0;
    std::vector<Track> tracks;
};

struct Bone {
    int32_t parent = -1;
    float local[12];        // 3x4, rows
    float inverse_bind[12];
};

// a vertex as the model file holds it
struct Vertex {
    float pos[3];
    float nrm[3];
    float uv[2];
    float rect[4];
    uint32_t bone[4];
    float weight[4];
    uint32_t flags;  // 2 chrome, 32 additive, 64 alpha glow, 512 hands
};

// a vertex as the renderer draws it: view space metres, x right, y up, z ahead
struct DrawVertex {
    float pos[3];
    float nrm[3];
    float uv[2];
    float rect[4];
    uint32_t flags;
};
static_assert(sizeof(DrawVertex) == 52);

struct Model {
    float root[12];
    std::vector<Bone> bones;
    std::vector<Vertex> verts;
    std::vector<uint32_t> indices;
    std::vector<Clip> clips;
    uint32_t tex_w = 0, tex_h = 0;
    std::vector<uint8_t> bgra;  // tex_w x tex_h, B G R A
    uint64_t id = 0;            // the renderer keys its texture by it

    const Clip* Find(const char* name) const;
};

// parses a PNR1 file; false with why
bool ParseModel(const std::vector<uint8_t>& file, Model& out, std::string& error);

struct Sound {
    std::vector<int16_t> pcm;  // interleaved
    uint32_t rate = 22050;
    uint16_t channels = 1;
};
bool ParseWav(const std::vector<uint8_t>& file, Sound& out);

// a sound a clip starts at a time
struct Event {
    std::string clip;
    float time = 0;
    std::string sound;
};

struct Weapon {
    std::string id;    // the folder's name
    std::string name;  // shown on screen
    std::shared_ptr<const Model> model;
    std::vector<std::pair<std::string, Sound>> sounds;  // by file name
    std::vector<Event> events;
    std::string fire_sound;
    float fire_volume = 1;
    bool hide_when_aiming = false;  // a scoped rifle: the game's scope shows instead
    // what makes it a weapon of its own: the shots go out through the game weapon in hand, these change them
    float damage = 1;     // times the damage of each hit
    float fire_rate = 1;  // times the rate of fire
    uint32_t magazine = 0;  // rounds a magazine holds; 0 shares the ammo of the game weapon in hand
    uint32_t reserve = 0;   // rounds carried besides the magazine, full at each level's start

    const Sound* FindSound(const std::string& file) const;
};

// mods/weapons/*/ once; later calls return the same list
const std::vector<std::shared_ptr<Weapon>>& All();

// the pose of a clip at a time, then the skinned vertices in view space (the model's root applied)
struct Pose {
    std::vector<float> global;  // 12 a bone: its pose times its inverse bind matrix
};
void PoseClip(const Model& m, const Clip* clip, float time, Pose& out);
// blend of two poses' local transforms is left out: a clip change cuts. mirror: the model drawn left for right
void Skin(const Model& m, const Pose& pose, bool mirror, std::vector<DrawVertex>& out);

// one draw for the renderer, taken by id in order with the game's draws
struct Frame {
    std::shared_ptr<const Model> model;
    std::vector<DrawVertex> verts;
    float projection[4];  // x scale, y scale, then depth = (z * [2] + [3]) / z
    float light[4];       // view direction towards the light, then the ambient share
};
uint64_t Submit(Frame frame);
std::shared_ptr<Frame> Take(uint64_t id);

}  // namespace weapons
