#include "common/menu_font.h"

#include <cmath>
#include <cstring>

#include "kernel/kernel.h"

namespace game {

namespace {

// Eurostile, the font of the options menu: its glyphs, then their texture in DXT3
constexpr char kFile[] = "D:\\Language\\Fonts\\Small.bin";
constexpr char kMagic[] = "4.1v";
constexpr size_t kTextureAt = 0x04;
constexpr size_t kLastGlyphAt = 0x1C;
constexpr size_t kFirstGlyph = 0x220;
// texture header
constexpr size_t kFormat = 0x0C;
constexpr size_t kTexels = 0x80;
constexpr uint32_t kDxt3 = 0x0E;

struct Glyph {
    float left;  // the lengths are shares of the texture
    float top;
    float width;
    float height;
    float before;
    float down;  // from the top of the line
    float advance;
    uint16_t code;
    uint16_t unused[5];
};
static_assert(sizeof(Glyph) == 0x28);

// a glyph's cell in the panel's picture, one below the other; the accents reach above the game's line
constexpr uint32_t kCellWidth = 32;
constexpr int kLine = 19;
constexpr int kAbove = 4;

struct Texture {
    const uint8_t* blocks;
    uint32_t width;
    uint32_t height;

    // a 4x4 block starts with its alpha, 4 bits a texel
    uint8_t Alpha(uint32_t x, uint32_t y) const {
        const uint8_t* block = blocks + (y / 4 * (width / 4) + x / 4) * 16;
        return uint8_t((block[y % 4 * 2 + x % 4 / 2] >> (x % 2 * 4) & 0xF) * 0x11);
    }
};

uint32_t Word(const std::vector<uint8_t>& file, size_t at) {
    uint32_t value;
    std::memcpy(&value, file.data() + at, sizeof(value));
    return value;
}

int Texels(float share, uint32_t size) { return int(std::lround(share * float(size))); }

void CopyGlyph(const Texture& from, const Glyph& glyph, uint8_t* cell) {
    int left = Texels(glyph.left, from.width);
    int top = Texels(glyph.top, from.height);
    int width = Texels(glyph.width, from.width);
    int height = Texels(glyph.height, from.height);
    int down = kAbove + Texels(glyph.down, from.height);
    // the spaces have no picture
    if (left < 0 || top < 0 || left + width > int(from.width) || top + height > int(from.height)) return;
    for (int y = 0; y < height; y++) {
        if (down + y < 0 || down + y >= kLine) continue;
        for (int x = 0; x < width; x++) {
            cell[size_t(down + y) * kCellWidth + size_t(x)] = from.Alpha(uint32_t(left + x), uint32_t(top + y));
        }
    }
}

}  // namespace

app::PictureFont MenuFont() {
    std::vector<uint8_t> file;
    if (!kernel::ReadGameFile(kFile, file) || file.size() < kFirstGlyph) return {};
    if (std::memcmp(file.data(), kMagic, 4) != 0) return {};
    size_t header = Word(file, kTextureAt);
    size_t last = Word(file, kLastGlyphAt);
    if (header + kTexels > file.size() || last + sizeof(Glyph) > header) return {};
    uint32_t format = Word(file, header + kFormat);
    Texture texture{file.data() + header + kTexels, 1u << (format >> 20 & 0xF), 1u << (format >> 24 & 0xF)};
    size_t texels = size_t(texture.width) * texture.height;  // a byte each
    if ((format >> 8 & 0xFF) != kDxt3 || header + kTexels + texels > file.size()) return {};

    app::PictureFont font;
    font.width = kCellWidth;
    font.line = kLine;
    for (size_t at = kFirstGlyph; at <= last; at += sizeof(Glyph)) {
        Glyph glyph;
        std::memcpy(&glyph, file.data() + at, sizeof(glyph));
        int width = Texels(glyph.width, texture.width);
        if (width < 0 || width > int(kCellWidth)) continue;
        size_t top = font.letters.size() * kLine;
        font.alpha.resize((top + kLine) * kCellWidth);
        CopyGlyph(texture, glyph, font.alpha.data() + top * kCellWidth);
        font.letters.push_back({.code = glyph.code,
                                .left = 0,
                                .top = uint16_t(top),
                                .right = uint16_t(width),
                                .bottom = uint16_t(top + kLine),
                                .before = int16_t(Texels(glyph.before, texture.width)),
                                .advance = int16_t(Texels(glyph.advance, texture.width))});
    }
    return font;
}

}  // namespace game
