// Black's pages on the SDK's F10 panel, and the same rows for the game's own options menu
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <imgui.h>

#include "app/app.h"
#include "app/panel.h"
#include "audio/audio.h"
#include "common/gyro.h"
#include "common/menu.h"
#include "common/monitor.h"
#include "common/mouse_keyboard.h"
#include "common/options.h"
#include "common/translations.h"
#include "d3d/backend_common.h"
#include "d3d/fsr.h"
#include "gpu/backend.h"

namespace app {

namespace {

// the cover art's brass on black
constexpr panel::Colors kColors{
    .background{0.035f, 0.03f, 0.025f, 0.94f},
    .border{0.72f, 0.58f, 0.30f, 0.85f},
    .line{0.86f, 0.69f, 0.34f, 0.35f},
    .text{0.90f, 0.88f, 0.84f, 1.0f},
    .heading{0.86f, 0.69f, 0.34f, 1.0f},
    .selected{0.30f, 0.23f, 0.10f, 1.0f},
    .tab{0.12f, 0.10f, 0.07f, 1.0f},
    .tab_hovered{0.20f, 0.16f, 0.09f, 1.0f},
    .button{0.17f, 0.14f, 0.08f, 1.0f},
    .button_hovered{0.40f, 0.31f, 0.14f, 1.0f},  // lighter than selected, so it shows on a selected row
};

constexpr Renderer kRenderers[] = {Renderer::D3D12, Renderer::D3D11, Renderer::Vulkan};
const char* const kRendererNames[] = {"DIRECTX 12", "DIRECTX 11", "VULKAN"};
constexpr uint32_t kAnisoValues[] = {0, 2, 4, 8, 16};
const char* const kAnisoNames[] = {"GAME DEFAULT", "2x", "4x", "8x", "16x"};
constexpr uint32_t kDistances[] = {1, 2, 4, 8, 12, 16};
const char* const kDistanceNames[] = {"GAME DEFAULT", "2x", "4x", "8x", "12x", "16x"};
constexpr uint32_t kMsaaValues[] = {0, 2, 4, 8};
// MSAA's sample counts, then TAA and FSR3
const char* const kAntiAliasingNames[] = {"OFF", "2x MSAA", "4x MSAA", "8x MSAA", "TAA", "FSR3"};
// render resolutions with FSR: fives and its modes' percentages, named
constexpr uint32_t kFsrPercents[] = {33, 35, 40, 45, 50, 55, 59, 60, 65, 67, 70, 75, 80, 85, 90, 95, 100};
constexpr uint32_t kAoValues[] = {0, 1, 2};
const char* const kAoNames[] = {"OFF", "SSAO", "GTAO"};
constexpr uint32_t kFmvScales[] = {0, 1};
const char* const kFmvScaleNames[] = {"FILL", "4:3"};
constexpr uint32_t kColourBlindModes[] = {0, 1, 2, 3};
const char* const kColourBlindNames[] = {"OFF", "PROTANOPIA", "DEUTERANOPIA", "TRITANOPIA"};
constexpr uint32_t kDumpFormats[] = {0, 1};
const char* const kDumpFormatNames[] = {"PNG", "DDS"};
constexpr uint32_t kAudioOutputs[] = {audio::kOutputAuto, audio::kOutputMono, audio::kOutputStereo,
                                      audio::kOutputSurround};
const char* const kAudioOutputNames[] = {"AUTOMATIC", "MONO", "2.0 STEREO", "5.1 SURROUND"};
// "auto" then game::kLanguages
const char* const kLanguageNames[] = {"AUTOMATIC", "ENGLISH", "FRENCH", "GERMAN", "ITALIAN", "SPANISH"};
constexpr uint32_t kFpsCaps[] = {30, 60, 75, 90, 120, 144, 165, 240, 360, kFpsCapRefresh, 0};

int NearestIndex(const uint32_t* values, int count, uint32_t value) {
    int best = 0;
    uint32_t best_d = UINT32_MAX;
    for (int i = 0; i < count; i++) {
        uint32_t d = values[i] > value ? values[i] - value : value - values[i];
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

// index nearest value, stepped first
template <size_t N>
int StepTable(const uint32_t (&values)[N], uint32_t& value, int step) {
    int i = NearestIndex(values, int(N), value);
    if (step) {
        i = panel::Wrap(i, step, int(N));
        value = values[i];
    }
    return i;
}

// the monitor's modes smallest first, so Left steps down; the primary's for empty
std::vector<Mode> Modes(const std::string& monitor) {
    std::vector<Mode> modes;
    std::wstring device(monitor.begin(), monitor.end());
    const wchar_t* name = device.empty() ? nullptr : device.c_str();
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsW(name, i, &dm); i++) {
        if (dm.dmBitsPerPel < 32 || dm.dmPelsWidth < 640) continue;
        Mode m{dm.dmPelsWidth, dm.dmPelsHeight};
        auto same = [&](const Mode& o) { return o.width == m.width && o.height == m.height; };
        if (std::none_of(modes.begin(), modes.end(), same)) modes.push_back(m);
    }
    std::sort(modes.begin(), modes.end(), [](const Mode& a, const Mode& b) {
        return a.width != b.width ? a.width < b.width : a.height < b.height;
    });
    return modes;
}

const char* OnOff(bool on) { return on ? "ON" : "OFF"; }

void Flip(bool& on, int step) {
    if (step) on = !on;
}

// applies and saves
void Changed(bool display) {
    if (display) ApplyDisplay();
    audio::SetOutputMode(game::Opt().audio_output);
    Save();
}

enum RowId { kDisplayMode, kResolution, kRenderResolution, kMaxFps, kVsync, kFpsCounter, kAniso, kReloadBlur,
             kSkipIntros, kSensitivity, kInvertMouse, kWalkSpeed, kFov, kViewmodelFov, kHoldAim, kDrawDistance, kMsaa,
             kAmbientOcclusion, kAudioOutput, kHdrOutput, kMonitor, kLanguage, kSmaa,
             kPauseOnFocusLoss, kFmvScale,
             kControllerHoldAim, kControllerSensitivity, kRumbleIntensity, kMenuAnimations,
             kGyroAiming, kGyroSensitivity, kAimAssist, kGyroAxis, kGyroButton, kGyroButtonMode, kGyroRecenter,
             kGyroCalibrate, kColourBlind, kSensitivityVertical, kAimHorizontal, kAimVertical, kInvertMouseX,
             kControllerVertical, kPadAimHorizontal, kPadAimVertical, kInvertPadX, kTextureReplacement,
             kTextureDumping, kDumpFormat, kDeadZone, kRenderer, kSprint, kAimDownSights, kLean,
             kVoiceVolume, kSilverWeapons };

using rows::Kind;
using rows::Row;

constexpr Row kSettingsRows[] = {
    {Kind::Heading, -1, "DISPLAY"},
    {Kind::Value, kMonitor, "MONITOR"},
    {Kind::Value, kDisplayMode, "DISPLAY MODE"},
    {Kind::Value, kResolution, "RESOLUTION"},
    {Kind::Value, kRenderResolution, "RENDER RESOLUTION"},
    {Kind::Value, kFov, "FIELD OF VIEW"},
    {Kind::Value, kViewmodelFov, "VIEWMODEL FIELD OF VIEW"},
    {Kind::Value, kVsync, "VERTICAL SYNC"},
    {Kind::Value, kHdrOutput, "HDR OUTPUT"},
    {Kind::Value, kMaxFps, "MAX FRAME RATE"},
    {Kind::Value, kFpsCounter, "FPS COUNTER"},
    {Kind::Value, kFmvScale, "FMV SCALE"},
    {Kind::Value, kColourBlind, "COLOUR BLIND MODE"},
    {Kind::Heading, -1, "GRAPHICS"},
    {Kind::Value, kRenderer, "RENDERER"},
    {Kind::Value, kAmbientOcclusion, "AMBIENT OCCLUSION"},
    {Kind::Value, kMsaa, "ANTI ALIASING"},
    {Kind::Value, kSmaa, "SMAA"},
    {Kind::Value, kAniso, "ANISOTROPIC FILTERING"},
    {Kind::Value, kDrawDistance, "DRAW DISTANCE"},
    {Kind::Value, kReloadBlur, "RELOAD BLUR"},
    {Kind::Heading, -1, "GAMEPLAY"},
    {Kind::Value, kSprint, "SPRINT"},
    {Kind::Value, kLean, "LEANING"},
    {Kind::Value, kAimDownSights, "AIM DOWN SIGHTS"},
    {Kind::Value, kSilverWeapons, "SILVER WEAPONS"},
    {Kind::Heading, -1, "GENERAL"},
    {Kind::Value, kSkipIntros, "SKIP INTROS"},
    {Kind::Value, kMenuAnimations, "MENU ANIMATIONS"},
    {Kind::Value, kPauseOnFocusLoss, "PAUSE ON FOCUS LOSS"},
    {Kind::Value, kLanguage, "LANGUAGE"},
    {Kind::Value, kAudioOutput, "AUDIO OUTPUT"},
    {Kind::Value, kVoiceVolume, "VOICE VOLUME"},
    {Kind::Heading, -1, "TEXTURES"},
    {Kind::Value, kTextureReplacement, "TEXTURE REPLACEMENT"},
    {Kind::Value, kTextureDumping, "TEXTURE DUMPING"},
    {Kind::Value, kDumpFormat, "DUMP FORMAT"},
};

const std::vector<Row>& InputRows() {
    static const std::vector<Row> list = [] {
        std::vector<Row> out = {{Kind::Heading, -1, "MOUSE"},
                                {Kind::Value, kSensitivity, "HORIZONTAL SENSITIVITY"},
                                {Kind::Value, kSensitivityVertical, "VERTICAL SENSITIVITY"},
                                {Kind::Value, kAimHorizontal, "AIM HORIZONTAL SENSITIVITY"},
                                {Kind::Value, kAimVertical, "AIM VERTICAL SENSITIVITY"},
                                {Kind::Value, kInvertMouseX, "INVERT X AXIS"},
                                {Kind::Value, kInvertMouse, "INVERT Y AXIS"},
                                {Kind::Value, kHoldAim, "HOLD TO AIM"},
                                {Kind::Heading, -1, "KEYBOARD"}};
        size_t count = 0;
        const input::Action* actions = input::Actions(&count);
        for (size_t i = 0; i < count; i++) out.push_back({Kind::Bind, int(i), actions[i].label});
        out.push_back({Kind::Value, kWalkSpeed, "WALK SPEED"});
        return out;
    }();
    return list;
}

constexpr Row kControllerRows[] = {
    {Kind::Heading, -1, "GENERAL"},
    {Kind::Value, kControllerSensitivity, "HORIZONTAL SENSITIVITY"},
    {Kind::Value, kControllerVertical, "VERTICAL SENSITIVITY"},
    {Kind::Value, kPadAimHorizontal, "AIM HORIZONTAL SENSITIVITY"},
    {Kind::Value, kPadAimVertical, "AIM VERTICAL SENSITIVITY"},
    {Kind::Value, kInvertPadX, "INVERT X AXIS"},
    {Kind::Value, kControllerHoldAim, "HOLD TO AIM"},
    {Kind::Value, kAimAssist, "AIM ASSIST"},
    {Kind::Value, kDeadZone, "DEADZONE"},
    {Kind::Value, kRumbleIntensity, "RUMBLE INTENSITY"},
    {Kind::Heading, -1, "GYRO"},
    {Kind::Value, kGyroAiming, "GYRO AIMING"},
    {Kind::Value, kGyroSensitivity, "GYRO SENSITIVITY"},
    {Kind::Value, kGyroAxis, "GYRO AXIS"},
    {Kind::Value, kGyroButton, "GYRO BUTTON"},
    {Kind::Value, kGyroButtonMode, "GYRO BUTTON MODE"},
    {Kind::Value, kGyroRecenter, "RECENTER BUTTON"},
    {Kind::Value, kGyroCalibrate, "CALIBRATE GYRO"},
};

// the setting an ON / OFF row flips, nullptr for any other row
bool* ToggleFlag(Settings& s, int id) {
    game::Options& o = game::Opt();
    switch (id) {
        case kVsync: return &s.vsync;
        case kFpsCounter: return &o.fps_counter;
        case kHdrOutput: return &o.hdr_output;
        case kReloadBlur: return &o.reload_blur;
        case kSmaa: return &o.smaa;
        case kSprint: return &o.sprint;
        case kLean: return &o.lean;
        case kAimDownSights: return &o.aim_down_sights;
        case kSilverWeapons: return &o.silver_weapons;
        case kSkipIntros: return &o.skip_intros;
        case kMenuAnimations: return &o.menu_animations;
        case kPauseOnFocusLoss: return &o.pause_on_focus_loss;
        case kInvertMouse: return &o.invert_mouse;
        case kInvertMouseX: return &o.invert_mouse_x;
        case kTextureReplacement: return &s.custom_textures;
        case kTextureDumping: return &s.dump_textures;
        case kInvertPadX: return &o.invert_controller_x;
        case kHoldAim: return &o.hold_aim;
        case kControllerHoldAim: return &o.controller_hold_aim;
        case kGyroAiming: return &o.gyro.enabled;
        case kAimAssist: return &o.aim_assist;
        default: return nullptr;
    }
}

bool DisplayRow(int id) { return id == kMonitor || id == kDisplayMode || id == kResolution; }

bool HdrMissing(int id) { return id == kHdrOutput && !game::g_hdr_display; }

// shown dimmed and left as it is
bool Greyed(int id) { return HdrMissing(id) || (id == kDumpFormat && !Get().dump_textures); }

std::string g_display_monitor;  // the held monitor, beside the held display settings

// the monitor setting to read or write beside s: the held one beside the held display settings
std::string& MonitorSetting(Settings& s) {
    if (&s == &Get()) return game::Opt().monitor;
    return g_display_monitor;
}

// the setting's monitor in the list, the primary's index when it is not connected
int MonitorIndex(const std::vector<game::Display>& list, const std::string& monitor) {
    int primary = 0;
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i].device == monitor) return int(i);
        if (list[i].primary) primary = int(i);
    }
    return primary;
}

// the mode shown, stepped first when step is not zero
Mode StepResolution(Settings& s, int step) {
    static std::map<std::string, std::vector<Mode>> cache;
    std::vector<game::Display> monitors = game::Displays();
    std::string device;  // the setting's monitor, the primary when it is not connected
    Mode desktop = Desktop();
    if (!monitors.empty()) {
        int index = MonitorIndex(monitors, MonitorSetting(s));
        device = monitors[size_t(index)].device;
        desktop = monitors[size_t(index)].desktop;
    }
    auto [it, fresh] = cache.try_emplace(device);
    if (fresh) it->second = Modes(device);
    const std::vector<Mode>& modes = it->second;
    Mode m = s.width && s.height ? Mode{s.width, s.height} : desktop;
    int i = 0;
    for (size_t k = 0; k < modes.size(); k++) {
        if (modes[k].width == m.width && modes[k].height == m.height) i = int(k);
    }
    if (step && !modes.empty()) {
        m = modes[size_t(panel::Wrap(i, step, int(modes.size())))];
        // the desktop's own mode is kept as 0, which follows the desktop
        bool native = m.width == desktop.width && m.height == desktop.height;
        s.width = native ? 0 : m.width;
        s.height = native ? 0 : m.height;
    }
    return m;
}

// both field of view rows: 45 to 140 in steps of 1, 70 the game's own
constexpr int kFovMin = 45;
constexpr int kFovMax = 140;
constexpr uint32_t kGameFov = 70;

void FovText(uint32_t fov, char (&text)[64]) {
    std::snprintf(text, sizeof(text), fov == kGameFov ? "%u (DEFAULT)" : "%u", fov);
}

// the monitor shown, stepped first when step is not zero
void StepMonitor(int step, Settings& s, char (&text)[64]) {
    std::vector<game::Display> list = game::Displays();
    if (list.empty()) {
        std::snprintf(text, sizeof(text), "PRIMARY");
        return;
    }
    int current = MonitorIndex(list, MonitorSetting(s));
    int i = panel::Wrap(current, step, int(list.size()));
    const game::Display& d = list[size_t(i)];
    // another monitor starts on its own desktop mode
    if (step && i != current) {
        MonitorSetting(s) = d.device;
        s.width = 0;
        s.height = 0;
    }
    const char* format = d.primary ? "%d: %ux%u (PRIMARY)" : "%d: %ux%u";
    std::snprintf(text, sizeof(text), format, d.number, d.desktop.width, d.desktop.height);
}

// with FSR: kFsrPercents, a mode's percentage named
void StepFsrResolution(Settings& s, int step, char (&text)[64]) {
    uint32_t percent = kFsrPercents[StepTable(kFsrPercents, s.render_percent, step)];
    std::snprintf(text, sizeof(text), "%u%%", percent);
    for (const fsr::ModePoint& m : fsr::kModes) {
        if (m.percent == percent) std::snprintf(text, sizeof(text), "%u%% %s", percent, m.name);
    }
}

// the display rows that are no ON / OFF, stepped first; false for another row
bool StepDisplayRow(int id, int step, Settings& s, char (&text)[64]) {
    game::Options& o = game::Opt();
    switch (id) {
        case kMonitor:
            StepMonitor(step, s, text);
            return true;
        case kDisplayMode: {
            static const char* const kModes[] = {"FULLSCREEN", "BORDERLESS", "WINDOWED"};
            int count = int(std::size(kModes));
            if (step) s.display_mode = DisplayMode(panel::Wrap(int(s.display_mode), step, count));
            std::snprintf(text, sizeof(text), "%s", kModes[std::min(int(s.display_mode), count - 1)]);
            return true;
        }
        case kResolution: {
            Mode m = StepResolution(s, step);
            std::snprintf(text, sizeof(text), "%ux%u", m.width, m.height);
            return true;
        }
        case kRenderResolution: {
            if (o.fsr) {
                StepFsrResolution(s, step, text);
                return true;
            }
            // 20% to 200% in steps of 5
            if (step) s.render_percent = uint32_t(panel::StepRange(int(s.render_percent), 20, 200, 5, step));
            Mode out = Output();
            std::snprintf(text, sizeof(text), "%u%% (%ux%u)", s.render_percent, out.width * s.render_percent / 100,
                          out.height * s.render_percent / 100);
            return true;
        }
        case kFmvScale:
            std::snprintf(text, sizeof(text), "%s", kFmvScaleNames[StepTable(kFmvScales, o.fmv_scale, step)]);
            return true;
        case kColourBlind: {
            int mode = StepTable(kColourBlindModes, o.colour_blind, step);
            std::snprintf(text, sizeof(text), "%s", kColourBlindNames[mode]);
            return true;
        }
        case kDumpFormat: {
            int format = StepTable(kDumpFormats, s.texture_dump_format, step);
            std::snprintf(text, sizeof(text), "%s", kDumpFormatNames[format]);
            return true;
        }
        case kFov:
            if (step) o.fov = uint32_t(panel::StepRange(int(o.fov), kFovMin, kFovMax, 1, step));
            FovText(o.fov, text);
            return true;
        case kViewmodelFov:
            if (step) o.viewmodel_fov = uint32_t(panel::StepRange(int(o.viewmodel_fov), kFovMin, kFovMax, 1, step));
            FovText(o.viewmodel_fov, text);
            return true;
        case kMaxFps: {
            uint32_t cap = kFpsCaps[StepTable(kFpsCaps, s.fps_cap, step)];
            if (cap == kFpsCapRefresh) std::snprintf(text, sizeof(text), "REFRESH RATE");
            else if (cap) std::snprintf(text, sizeof(text), "%u", cap);
            else std::snprintf(text, sizeof(text), "UNLIMITED");
            return true;
        }
        default:
            return false;
    }
}

// a renderer this PC starts, checked once
bool RendererSupported(Renderer r) {
    static const bool d3d12 = gpu::D3D12Supported();
    static const bool d3d11 = gpu::D3D11Supported();
    static const bool vulkan = gpu::VulkanSupported();
    if (r == Renderer::Vulkan) return vulkan;
    return r == Renderer::D3D12 ? d3d12 : d3d11;
}

// the renderer the setting draws with, stepped first to the next one this PC starts; the swap is live
void StepRenderer(int step, Settings& s, char (&text)[64]) {
    int count = int(std::size(kRenderers));
    int i = int(std::find(std::begin(kRenderers), std::end(kRenderers), s.renderer) - std::begin(kRenderers));
    for (int tried = 0; step && tried < count; tried++) {
        i = panel::Wrap(i, step, count);
        if (RendererSupported(kRenderers[i])) break;
    }
    if (step) s.renderer = kRenderers[i];
    std::snprintf(text, sizeof(text), "%s", kRendererNames[i]);
}

// the graphics rows that are no ON / OFF, stepped first; false for another row
bool StepGraphicsRow(int id, int step, Settings& s, char (&text)[64]) {
    game::Options& o = game::Opt();
    switch (id) {
        case kRenderer:
            StepRenderer(step, s, text);
            return true;
        case kMsaa: {
            constexpr int kTaa = int(std::size(kMsaaValues));
            constexpr int kFsr = kTaa + 1;
            int i = NearestIndex(kMsaaValues, kTaa, o.msaa);
            if (o.taa) i = kTaa;
            if (o.fsr) i = kFsr;
            if (step) {
                i = panel::Wrap(i, step, kFsr + 1);
                o.taa = i == kTaa;
                o.fsr = i == kFsr;
                o.msaa = i < kTaa ? kMsaaValues[i] : 0;
            }
            const char* note = i == kFsr ? fsr::StatusNote(fsr::UpscalingStatus()) : "";
            std::snprintf(text, sizeof(text), "%s%s", kAntiAliasingNames[i], note);
            return true;
        }
        case kAniso:
            std::snprintf(text, sizeof(text), "%s", kAnisoNames[StepTable(kAnisoValues, s.aniso, step)]);
            return true;
        case kAmbientOcclusion:
            std::snprintf(text, sizeof(text), "%s", kAoNames[StepTable(kAoValues, o.ambient_occlusion, step)]);
            return true;
        case kDrawDistance:
            std::snprintf(text, sizeof(text), "%s", kDistanceNames[StepTable(kDistances, o.draw_distance, step)]);
            return true;
        default:
            return false;
    }
}

// 0.1 to 20.0 in steps of 0.1, shown as five times the stored value so the game's own turn across reads 5.0
void StepSensitivity(float& value, int step, char (&text)[64]) {
    int shown = std::clamp(int(std::lround(value * 50.0f)), 1, 200);
    if (step) {
        shown = panel::StepRange(shown, 1, 200, 1, step);
        value = float(shown) / 50.0f;
    }
    std::snprintf(text, sizeof(text), "%.1f", float(shown) / 10.0f);
}

// 0.1 to 5.0 in steps of 0.1
void StepGyroSensitivity(float& value, int step, char (&text)[64]) {
    if (step) {
        int tenths = panel::StepRange(int(std::lround(value * 10.0f)), 1, 50, 1, step);
        value = float(tenths) / 10.0f;
    }
    std::snprintf(text, sizeof(text), "%.1f", value);
}

// the setting of kLanguageNames[i]
const char* LanguageCode(int i) { return i ? game::kLanguages[i - 1] : "auto"; }

// one of names, stepped first
template <size_t N>
void StepName(uint32_t& value, const char* const (&names)[N], int step, char (&text)[64]) {
    value = uint32_t(panel::Wrap(int(std::min<size_t>(value, N - 1)), step, int(N)));
    std::snprintf(text, sizeof(text), "%s", names[value]);
}

// the setting a sensitivity row steps, nullptr for any other row
float* Sensitivity(game::Options& o, int id) {
    switch (id) {
        case kSensitivity: return &o.mouse_sensitivity;
        case kSensitivityVertical: return &o.mouse_vertical_sensitivity;
        case kAimHorizontal: return &o.aim_horizontal_sensitivity;
        case kAimVertical: return &o.aim_vertical_sensitivity;
        case kControllerSensitivity: return &o.controller_sensitivity;
        case kControllerVertical: return &o.controller_vertical_sensitivity;
        case kPadAimHorizontal: return &o.controller_aim_horizontal_sensitivity;
        case kPadAimVertical: return &o.controller_aim_vertical_sensitivity;
        case kGyroSensitivity: return &o.gyro.sensitivity;
        default: return nullptr;
    }
}

// the general, mouse and keyboard and controller rows that are no ON / OFF, stepped first
void StepInputRow(int id, int step, char (&text)[64]) {
    game::Options& o = game::Opt();
    if (float* sensitivity = Sensitivity(o, id)) {
        if (id == kGyroSensitivity) StepGyroSensitivity(*sensitivity, step, text);
        else StepSensitivity(*sensitivity, step, text);
        return;
    }
    switch (id) {
        case kDeadZone: {
            float zone = o.controller_dead_zone > 0.0f ? o.controller_dead_zone : game::kGameDeadZone;
            // 0.1 to 1.0 in steps of 0.1
            if (step) o.controller_dead_zone = float(panel::StepRange(int(std::lround(zone * 10.0f)), 1, 10, 1, step)) / 10.0f;
            if (o.controller_dead_zone == 0.0f) {
                std::snprintf(text, sizeof(text), "%.1f (DEFAULT)", game::kGameDeadZone);
            } else {
                std::snprintf(text, sizeof(text), "%.1f", o.controller_dead_zone);
            }
            break;
        }
        case kAudioOutput:
            std::snprintf(text, sizeof(text), "%s", kAudioOutputNames[StepTable(kAudioOutputs, o.audio_output, step)]);
            break;
        case kGyroAxis:
            StepName(o.gyro.axis, gyro::kAxisNames, step, text);
            break;
        case kGyroButton:
            StepName(o.gyro.button, gyro::kButtonNames, step, text);
            break;
        case kGyroButtonMode:
            StepName(o.gyro.button_mode, gyro::kButtonModeNames, step, text);
            break;
        case kGyroRecenter:
            StepName(o.gyro.recenter_button, gyro::kButtonNames, step, text);
            break;
        case kGyroCalibrate:
            if (step) gyro::StartCalibration();
            std::snprintf(text, sizeof(text), "%s", gyro::Calibrating() ? "KEEP STILL" : "START");
            break;
        case kRumbleIntensity:
            // 10% to 200% in steps of 10
            if (step) o.rumble_intensity = uint32_t(panel::StepRange(int(o.rumble_intensity), 10, 200, 10, step));
            std::snprintf(text, sizeof(text), "%u%%", o.rumble_intensity);
            break;
        case kVoiceVolume:
            // 0% to 100% in the steps of the game's own volumes
            if (step) o.voice_volume = uint32_t(panel::StepRange(int(o.voice_volume), 0, 100, 4, step));
            std::snprintf(text, sizeof(text), "%u%%", o.voice_volume);
            break;
        case kWalkSpeed:
            // 10% to 100% in steps of 5
            if (step) o.walk_speed = uint32_t(panel::StepRange(int(o.walk_speed), 10, 100, 5, step));
            std::snprintf(text, sizeof(text), "%u%%", o.walk_speed);
            break;
        case kLanguage: {
            int count = int(std::size(kLanguageNames));
            int i = 0;
            while (i < count - 1 && o.language != LanguageCode(i)) i++;
            if (step) {
                i = panel::Wrap(i, step, count);
                o.language = LanguageCode(i);
            }
            bool restart = game::ResolveLanguage(o.language) != game::BootLanguage();
            const char* format = restart ? "%s (RESTART)" : "%s";
            std::snprintf(text, sizeof(text), format, kLanguageNames[i]);
            break;
        }
    }
}

// steps the value first when step is not zero
std::string RowText(int id, int step, Settings& s = Get()) {
    if (HdrMissing(id)) return "NOT SUPPORTED";
    char text[64] = "";
    if (bool* on = ToggleFlag(s, id)) {
        Flip(*on, step);
        std::snprintf(text, sizeof(text), "%s", OnOff(*on));
    } else if (!StepDisplayRow(id, step, s, text) && !StepGraphicsRow(id, step, s, text)) {
        StepInputRow(id, step, text);
    }
    if (step && &s == &Get()) Changed(DisplayRow(id));
    return text;
}

constexpr const char* kUnbound = "UNBOUND";

std::string KeyText(std::string keys) {
    if (keys.empty()) return kUnbound;
    for (char& c : keys) c = c == ',' ? '/' : char(std::toupper(uint8_t(c)));
    return keys;
}

constexpr int kSettingsPage = 0;
constexpr int kKeyboardPage = 1;
constexpr int kControllerPage = 2;

// the MOUSE AND KEYBOARD page's values, its binds aside
void CopyKeyboardValues(game::Options& to, const game::Options& from) {
    to.mouse_sensitivity = from.mouse_sensitivity;
    to.mouse_vertical_sensitivity = from.mouse_vertical_sensitivity;
    to.aim_horizontal_sensitivity = from.aim_horizontal_sensitivity;
    to.aim_vertical_sensitivity = from.aim_vertical_sensitivity;
    to.invert_mouse = from.invert_mouse;
    to.invert_mouse_x = from.invert_mouse_x;
    to.hold_aim = from.hold_aim;
    to.walk_speed = from.walk_speed;
}

void CopyControllerValues(game::Options& to, const game::Options& from) {
    to.controller_hold_aim = from.controller_hold_aim;
    to.aim_assist = from.aim_assist;
    to.controller_sensitivity = from.controller_sensitivity;
    to.controller_vertical_sensitivity = from.controller_vertical_sensitivity;
    to.controller_aim_horizontal_sensitivity = from.controller_aim_horizontal_sensitivity;
    to.controller_aim_vertical_sensitivity = from.controller_aim_vertical_sensitivity;
    to.invert_controller_x = from.invert_controller_x;
    to.controller_dead_zone = from.controller_dead_zone;
    to.rumble_intensity = from.rumble_intensity;
    to.gyro = from.gyro;
}

void RestoreDefaults(int page) {
    game::Options& o = game::Opt();
    if (page == kControllerPage) {
        CopyControllerValues(o, game::Options{});
        Save();
        return;
    }
    if (page == kKeyboardPage) {
        CopyKeyboardValues(o, game::Options{});
        input::ResetBindings();
        return;
    }
    game::Options keep = o;
    Get() = Settings{};
    Get().custom_textures = game::kCustomTexturesDefault;
    Get().fps_cap = kFpsCapRefresh;
    o = game::Options{};
    CopyKeyboardValues(o, keep);
    CopyControllerValues(o, keep);
    o.keys = keep.keys;
    Changed(true);
}

// the monitor, display mode, resolution and renderer wait for Apply, as Windows' display settings do
std::atomic<bool> g_display_held{false};
Settings g_display;  // the held ones, the monitor in g_display_monitor

bool WaitsForApply(int id) { return DisplayRow(id) || id == kRenderer; }

bool DisplayChanged() {
    const Settings& s = Get();
    return g_display_monitor != game::Opt().monitor || g_display.display_mode != s.display_mode ||
           g_display.width != s.width || g_display.height != s.height;
}

void HoldDisplay(int id, int step) {
    const Settings& s = Get();
    if (!g_display_held) {
        g_display_monitor = game::Opt().monitor;
        g_display.display_mode = s.display_mode;
        g_display.width = s.width;
        g_display.height = s.height;
        g_display.renderer = s.renderer;
    }
    RowText(id, step, g_display);
    g_display_held = DisplayChanged() || g_display.renderer != s.renderer;
}

void Apply() {
    Settings& s = Get();
    bool display = DisplayChanged();
    game::Opt().monitor = g_display_monitor;
    s.display_mode = g_display.display_mode;
    s.width = g_display.width;
    s.height = g_display.height;
    s.renderer = g_display.renderer;
    g_display_held = false;
    Changed(display);
}

// a row waiting for its key: held keys come up first, and the key pressed comes up before the panel takes it again
enum class Capture { LetGo, Press, Done };
std::atomic<int> g_capture{-1};  // the row, -1 when idle
int g_capture_slot = 0;          // its box: 0 the key, 1 the alternate
Capture g_capture_stage = Capture::LetGo;
int g_capture_done = 0;          // the frame it ended on
bool g_key_pointed = false;      // a box with a key in it is under the mouse or focused, this frame

// the action's key and its alternate as their boxes show them, the alternate blank when there is none
std::vector<std::string> KeyBoxes(size_t action) {
    std::string keys = input::Binding(action);
    size_t comma = keys.find(',');
    std::string second;
    if (comma != std::string::npos) second = keys.substr(comma + 1);
    second = second.substr(0, second.find(','));
    if (!second.empty()) second = KeyText(second);
    return {KeyText(keys.substr(0, comma)), second};
}

constexpr float kKeyBoxEms = 10.0f;  // a key box's width

// not under a bind or on the click that ended one
bool CaptureFree() { return g_capture < 0 && ImGui::GetFrameCount() > g_capture_done + 1; }

// the box's key; Enter or a click starts its capture, right click or Delete clears it
void KeyBox(int action, int slot, const std::string& key, float x, float w, const panel::RowBox& row) {
    bool capturing = g_capture == action && g_capture_slot == slot && g_capture_stage != Capture::Done;
    ImGui::SetCursorPos(ImVec2(x, row.row_y));
    ImGui::PushID(slot);
    bool pressed = ImGui::InvisibleButton("##key", ImVec2(w, row.row_h));
    bool pointed = panel::ItemFocused() || ImGui::IsItemHovered();
    bool deleted = pointed && ImGui::IsKeyPressed(ImGuiKey_Delete, false);
    bool cleared = ImGui::IsItemClicked(ImGuiMouseButton_Right) || deleted;
    if (pointed && !key.empty() && key != kUnbound) g_key_pointed = true;
    ImU32 back = ImGui::GetColorU32(capturing || pointed ? ImGuiCol_Header : ImGuiCol_FrameBg);
    ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), back);
    std::string text = key;  // key names as they are
    if (capturing) text = Ui("PRESS A KEY");
    else if (key == kUnbound) text = Ui(kUnbound);
    float pad = (w - ImGui::CalcTextSize(text.c_str()).x) * 0.5f;
    ImGui::SetCursorPos(ImVec2(x + std::max(pad, 0.0f), row.row_y));
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(capturing ? kColors.heading : kColors.text, "%s", text.c_str());
    ImGui::PopID();
    if (!CaptureFree()) return;
    if (cleared) input::Bind(size_t(action), 0, slot);
    if (!pressed) return;
    g_capture_slot = slot;
    g_capture_stage = Capture::LetGo;
    g_capture = action;
}

// label left, the key and its alternate right, ending where the other rows' values do
void KeyRow(const Row& r) {
    panel::RowBox row = panel::MeasureRow();
    std::vector<std::string> keys = KeyBoxes(size_t(r.id));
    float gap = ImGui::GetStyle().ItemSpacing.x;
    float w = ImGui::GetFontSize() * kKeyBoxEms;
    float end = row.row_x + row.row_w - row.row_h - gap;
    ImGui::PushID(r.label);
    panel::RowLabel(row, r.label);
    KeyBox(r.id, 0, keys[0], end - w * 2 - gap, w, row);
    KeyBox(r.id, 1, keys[1], end - w, w, row);
    ImGui::PopID();
    panel::EndRow(row);
}

// Escape cancels, any other bindable key or mouse button binds
void PollCapture() {
    if (g_capture < 0) return;
    int vk = input::PressedKey();
    if (g_capture_stage == Capture::Press) {
        if (!vk) return;
        if (vk != VK_ESCAPE) input::Bind(size_t(g_capture.load()), vk, g_capture_slot);
        g_capture_stage = Capture::Done;
        return;
    }
    if (vk) return;
    if (g_capture_stage == Capture::LetGo) {
        g_capture_stage = Capture::Press;
        return;
    }
    g_capture = -1;
    g_capture_done = ImGui::GetFrameCount();
}

void ValueRow(const Row& r) {
    bool held = g_display_held && WaitsForApply(r.id);
    bool greyed = Greyed(r.id);
    std::string value = RowText(r.id, 0, held ? g_display : Get());
    // no BeginDisabled: ImGui would jump over the row
    if (greyed) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().DisabledAlpha);
    int step = panel::OptionRow(r.label, value.c_str());
    if (greyed) ImGui::PopStyleVar();
    if (!step || greyed) return;
    if (WaitsForApply(r.id)) HoldDisplay(r.id, step);
    else RowText(r.id, step);
}

template <int page>
void DrawRows() {
    if (page != kKeyboardPage) g_capture = -1;
    g_key_pointed = false;
    size_t count = 0;
    const Row* list = rows::Page(page, &count);
    for (size_t i = 0; i < count; i++) {
        const Row& r = list[i];
        if (r.kind == Kind::Heading) panel::Section(r.label);
        else if (r.kind == Kind::Value) ValueRow(r);
        else KeyRow(r);
    }
    if (g_capture >= 0) panel::SetHint("Escape cancels");
    else if (g_key_pointed) panel::SetHint("Right click or Delete clears the key");
}

template <int page>
void Restore() {
    g_capture = -1;
    if (page == kSettingsPage) g_display_held = false;
    RestoreDefaults(page);
}

void Drop() {
    g_capture = -1;
    g_display_held = false;
}

}  // namespace

const rows::Row* rows::Page(int page, size_t* count) {
    if (page == kKeyboardPage) {
        *count = InputRows().size();
        return InputRows().data();
    }
    if (page == kControllerPage) {
        *count = std::size(kControllerRows);
        return kControllerRows;
    }
    static const std::vector<Row> rows = [] {
        std::vector<Row> out(std::begin(kSettingsRows), std::end(kSettingsRows));
        if (!game::HasLanguages()) std::erase_if(out, [](const Row& row) { return row.id == kLanguage; });
        return out;
    }();
    *count = rows.size();
    return rows.data();
}

std::string rows::Value(const Row& row, int step) {
    return row.kind == Kind::Bind ? KeyText(input::Binding(size_t(row.id))) : RowText(row.id, step);
}

void rows::Defaults(int page) { RestoreDefaults(page); }

bool rows::Enabled(const Row& row) { return row.kind != Kind::Value || !Greyed(row.id); }

float rows::Slider(const Row& row) {
    if (row.kind != Kind::Value || row.id != kVoiceVolume) return -1.0f;
    return float(std::min(game::Opt().voice_volume, 100u)) / 100.0f;
}

bool MenuOpen() { return panel::IsOpen(); }

bool Capturing() { return g_capture >= 0; }

void ToggleTextureReplacement() {
    Get().custom_textures = !Get().custom_textures;
    Changed(false);
}

void InitMenu() {
    panel::SetColors(kColors);
    panel::SetTranslation([](std::string_view english) { return Ui(english, false); });
    panel::SetSettingsPage({.draw = DrawRows<kSettingsPage>,
                            .restore = Restore<kSettingsPage>,
                            .held = [] { return g_display_held.load(); },
                            .apply = Apply,
                            .drop = Drop});
    panel::AddTab({"MOUSE AND KEYBOARD", DrawRows<kKeyboardPage>, Restore<kKeyboardPage>});
    panel::AddTab({"CONTROLLER", DrawRows<kControllerPage>, Restore<kControllerPage>});
}

void DrawUi(double fps) {
    static bool was_open = false;
    game::g_fps = float(fps);
    if (MenuOpen()) PollCapture();
    panel::Draw(fps);
    if (MenuOpen() && !was_open) input::ReleaseCursor();
    was_open = MenuOpen();
}

}  // namespace app
