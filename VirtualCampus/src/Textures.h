// Textures.h - texture creation.
// Every texture is generated procedurally on the CPU (value noise + fractal Brownian motion),
// uploaded with glTexImage2D, and mip-mapped.  If a PNG with the same name exists in
// assets/textures/ it is loaded instead - so you can drop in real photos of your campus.
//
//   facade.png  one window cell of a building wall   (alpha: 0 = plaster, ~0.6 = frame, 1 = glass)
//               replaces the plaster layer of the facade texture array
//   grass.png   ground        asphalt.png   roads      paving.png   footpaths      roof.png   roofs
//
// Building walls use a texture ARRAY (one layer per facade material: plaster, brick, stone cladding,
// glass curtain wall) plus a second array with each layer's normal map + height map (relief).
#pragma once
#include <glad/glad.h>
#include <glm/glm.hpp>
#include "stb_image.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#ifndef GL_TEXTURE_MAX_ANISOTROPY
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE          // core in GL 4.6, extension before that
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#endif

namespace tex {

// ---------------------------------------------------------------- noise
inline float hash(int x, int y, int seed) {
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + (unsigned)seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffff) / float(0xffffff);
}
// smooth value noise that tiles with the given period
inline float noise(float x, float y, int period, int seed) {
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    auto h = [&](int a, int b) { return hash(((a % period) + period) % period, ((b % period) + period) % period, seed); };
    float a = h(xi, yi), b = h(xi + 1, yi), c = h(xi, yi + 1), d = h(xi + 1, yi + 1);
    return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}
// fractal Brownian motion: several octaves of noise added together
inline float fbm(float u, float v, int baseFreq, int octaves, int seed) {
    float sum = 0, amp = 0.5f, norm = 0;
    int f = baseFreq;
    for (int o = 0; o < octaves; ++o) {
        sum += amp * noise(u * f, v * f, f, seed + o);
        norm += amp; amp *= 0.5f; f *= 2;
    }
    return sum / norm;
}

struct Image {
    int w, h;
    std::vector<unsigned char> px;   // RGBA8
    Image(int W, int H) : w(W), h(H), px(W * H * 4) {}
    void set(int x, int y, glm::vec4 c) {
        c = glm::clamp(c, 0.0f, 1.0f);
        unsigned char* p = &px[(y * w + x) * 4];
        p[0] = (unsigned char)(c.r * 255); p[1] = (unsigned char)(c.g * 255);
        p[2] = (unsigned char)(c.b * 255); p[3] = (unsigned char)(c.a * 255);
    }
};

// ---------------------------------------------------------------- facade materials (a texture array)
// Each layer is one "cell" of a wall: one window bay (4 m wide) by one floor (3.5 m high), v = 0 at
// the floor. The walls repeat the cell (uv = metres / cell size). Two arrays with the same layers:
//   albedo  rgb = colour, a = 0 wall (tinted with the building colour), ~0.6 frame, 1 glass
//   relief  rgb = tangent-space normal (x along the wall, y up, z out of the wall),
//           a   = height (1 = outermost: sunshades, mullions; 0 = RELIEF_DEPTH metres back)
// The shader uses the relief for normal mapping and parallax occlusion mapping, so windows sit in
// real recesses and sunshades cast shadows on them.
const float FACADE_CELL_W = 4.0f, FACADE_CELL_H = 3.5f, RELIEF_DEPTH = 0.30f;
enum FacadeMaterial { PLASTER = 0, BRICK = 1, STONE = 2, CURTAIN = 3, FACADE_LAYERS = 4 };
inline const char* facadeName(int m) {
    static const char* n[FACADE_LAYERS] = {"painted plaster", "exposed brick", "stone cladding", "glass curtain wall"};
    return n[m >= 0 && m < FACADE_LAYERS ? m : 0];
}
const int FACADE_RES = 512;

struct Cell { glm::vec4 col; float z; };   // colour + mask, relief height in metres (0..RELIEF_DEPTH)

// glass pane: darker at the bottom, brighter sky reflection at the top, one diagonal streak
inline glm::vec4 glassColour(float u, float v, float v0, float v1, glm::vec3 tint) {
    float g = 0.25f + 0.35f * (v - v0) / (v1 - v0);
    float streak = 0.08f * std::max(0.0f, 1.0f - std::abs((u - v * 0.6f) - 0.05f) * 12.0f);
    return glm::vec4(tint * g + glm::vec3(streak), 1.0f);
}

// The original look: painted plaster, a window with a sill and a concrete sunshade ("chajja").
inline Cell plasterCell(float u, float v, int x, int y) {
    float n = fbm(u, v, 8, 4, 11), grain = hash(x, y, 3);
    Cell c{glm::vec4(glm::vec3(0.88f + 0.12f * n), 0.0f), 0.22f + 0.004f * grain};
    if (v < 0.05f) c = {glm::vec4(glm::vec3(0.70f + 0.1f * n), 0), 0.235f};                    // floor slab band
    if (v > 0.25f && v < 0.30f && u > 0.17f && u < 0.83f) c = {glm::vec4(glm::vec3(0.95f), 0), 0.26f};   // sill
    if (v > 0.86f && v < 0.90f && u > 0.14f && u < 0.86f) c = {glm::vec4(glm::vec3(0.98f), 0), 0.30f};   // chajja
    if (v > 0.84f && v <= 0.86f && u > 0.16f && u < 0.84f) c = {glm::vec4(glm::vec3(0.62f + 0.05f * n), 0), 0.22f};
    bool inWin = u > 0.20f && u < 0.80f && v > 0.30f && v < 0.835f;
    bool inGlass = u > 0.23f && u < 0.77f && v > 0.33f && v < 0.805f && std::abs(u - 0.5f) > 0.012f;
    if (inWin) c = {glm::vec4(0.22f, 0.22f, 0.24f, 0.6f), 0.15f};                              // frame, in a reveal
    if (inGlass) c = {glassColour(u, v, 0.33f, 0.805f, {0.30f, 0.40f, 0.52f}), 0.06f};         // glass, deepest
    return c;
}

// Exposed red brick (running bond) with cream concrete window surrounds.
inline Cell brickCell(float u, float v, int x, int y) {
    const int COURSES = 40, BRICKS = 16;          // 87.5 mm courses, 250 mm bricks: both tile the cell exactly
    int row = int(v * COURSES);
    float bu = u * BRICKS + (row % 2) * 0.5f;
    float fu = bu - std::floor(bu), fv = v * COURSES - row;
    int id = int(std::floor(bu)) % BRICKS;
    float n = fbm(u, v, 16, 3, 71), h1 = hash(id, row, 61), h2 = hash(id, row, 62);
    Cell c;
    if (fu < 0.06f || fv < 0.14f) c = {glm::vec4(glm::vec3(0.70f, 0.68f, 0.63f) * (0.9f + 0.1f * n), 0), 0.205f};   // mortar
    else {
        glm::vec3 b = glm::mix(glm::vec3(0.58f, 0.27f, 0.17f), glm::vec3(0.71f, 0.39f, 0.25f), h1) * (0.85f + 0.15f * n);
        if (h2 > 0.92f) b *= 0.72f;                                                               // over-burnt brick
        c = {glm::vec4(b, 0), 0.22f + 0.004f * hash(x, y, 4)};
    }
    glm::vec3 concrete = glm::vec3(0.86f, 0.83f, 0.76f) * (0.94f + 0.06f * n);
    if (v < 0.04f) c = {glm::vec4(concrete, 0), 0.235f};                                          // floor band
    if (u > 0.16f && u < 0.84f && v > 0.25f && v < 0.90f) c = {glm::vec4(concrete, 0), 0.235f};  // window surround
    if (v > 0.25f && v < 0.29f && u > 0.15f && u < 0.85f) c = {glm::vec4(concrete * 1.05f, 0), 0.26f};   // sill
    if (v > 0.86f && v < 0.90f && u > 0.13f && u < 0.87f) c = {glm::vec4(concrete * 1.08f, 0), 0.30f};   // sunshade
    bool inWin = u > 0.20f && u < 0.80f && v > 0.30f && v < 0.835f;
    bool inGlass = u > 0.23f && u < 0.77f && v > 0.33f && v < 0.805f && std::abs(u - 0.5f) > 0.012f;
    if (inWin) c = {glm::vec4(0.20f, 0.20f, 0.22f, 0.6f), 0.15f};
    if (inGlass) c = {glassColour(u, v, 0.33f, 0.805f, {0.30f, 0.40f, 0.52f}), 0.06f};
    return c;
}

// Sandstone-coloured cladding panels (1 m x 0.7 m) with a wide aluminium ribbon window and a thin fin.
inline Cell stoneCell(float u, float v, int x, int y) {
    float pu = u * 4, pv = v * 5;
    float fu = pu - std::floor(pu), fv = pv - std::floor(pv);
    float id = hash(int(pu) % 4, int(pv) % 5, 81), n = fbm(u, v, 8, 4, 91);
    glm::vec3 s = glm::mix(glm::vec3(0.80f, 0.74f, 0.62f), glm::vec3(0.71f, 0.65f, 0.55f), id) * (0.9f + 0.1f * n);
    if (hash(x, y, 5) > 0.97f) s *= 0.85f;                                                        // speckles
    Cell c{glm::vec4(s, 0), 0.22f};
    if (fu < 0.012f || fv < 0.017f) c = {glm::vec4(s * 0.6f, 0), 0.205f};                        // 12 mm joints
    if (v > 0.82f && v < 0.85f && u > 0.06f && u < 0.94f) c = {glm::vec4(0.75f, 0.74f, 0.72f, 0), 0.30f};   // fin
    bool inWin = u > 0.08f && u < 0.92f && v > 0.30f && v < 0.80f;
    bool mullion = std::abs(u - 0.367f) < 0.008f || std::abs(u - 0.633f) < 0.008f;
    bool inGlass = u > 0.10f && u < 0.90f && v > 0.32f && v < 0.78f && !mullion;
    if (inWin) c = {glm::vec4(0.30f, 0.31f, 0.33f, 0.6f), 0.14f};
    if (inGlass) c = {glassColour(u, v, 0.32f, 0.78f, {0.28f, 0.42f, 0.44f}), 0.08f};
    return c;
}

// Glass curtain wall (the newer RV University blocks): spandrel panel at each floor slab, vision glass
// above, aluminium mullions every metre and transoms standing out of the glass.
inline Cell curtainCell(float u, float v, int, int) {
    float n = fbm(u, v, 4, 3, 101);
    float du = (u * 4 + 0.5f - std::floor(u * 4 + 0.5f) - 0.5f) * 1.0f;                    // metres to the nearest mullion
    bool mullion = std::abs(du) < 0.03f;
    bool transom = std::abs(v - 0.25f) * FACADE_CELL_H < 0.03f || v * FACADE_CELL_H < 0.03f || (1 - v) * FACADE_CELL_H < 0.03f;
    if (mullion || transom) return {glm::vec4(glm::vec3(0.62f, 0.64f, 0.66f) * (0.95f + 0.05f * n), 0.6f), 0.30f};
    if (v < 0.25f) return {glm::vec4(glm::vec3(0.24f, 0.29f, 0.35f) * (0.95f + 0.1f * n), 0), 0.22f};   // spandrel
    float pane = hash(int(u * 4) % 4, 0, 111);
    return {glassColour(u, v, 0.25f, 1.0f, glm::vec3(0.30f, 0.42f, 0.55f) * (0.92f + 0.12f * pane)), 0.20f};
}

struct LayerImages { Image albedo{FACADE_RES, FACADE_RES}, relief{FACADE_RES, FACADE_RES}; };

// Relief normals come from the height field by central differences (wrapping, so the cell still tiles).
// Pixel sizes are in metres, so the slopes are physically right even though the cell isn't square.
// The height field is first blurred a little (two separable box passes, radius 2 px = about 1.5 cm):
// that bevels every edge, so lighting rolls over the edges instead of flipping in one pixel, and
// the parallax search has no knife-edge steps to stair-step on.
inline void fillRelief(LayerImages& L, std::vector<float> z) {
    const int N = FACADE_RES;
    const float px = FACADE_CELL_W / N, py = FACADE_CELL_H / N;
    std::vector<float> tmp(z.size());
    for (int pass = 0; pass < 2; ++pass)
        for (int dir = 0; dir < 2; ++dir) {
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x) {
                    float s = 0;
                    for (int k = -2; k <= 2; ++k)
                        s += dir == 0 ? z[y * N + (x + k + N) % N] : z[((y + k + N) % N) * N + x];
                    tmp[y * N + x] = s / 5.0f;
                }
            z.swap(tmp);
        }
    auto Z = [&](int x, int y) { return z[((y + N) % N) * N + (x + N) % N]; };
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float dzdx = (Z(x + 1, y) - Z(x - 1, y)) / (2 * px), dzdy = (Z(x, y + 1) - Z(x, y - 1)) / (2 * py);
            glm::vec3 n = glm::normalize(glm::vec3(-dzdx, -dzdy, 1.0f));
            L.relief.set(x, y, glm::vec4(n * 0.5f + 0.5f, Z(x, y) / RELIEF_DEPTH));
        }
}

template <class F> inline LayerImages makeLayer(F cell) {
    const int N = FACADE_RES;
    LayerImages L;
    std::vector<float> z(N * N);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            Cell c = cell((x + 0.5f) / N, (y + 0.5f) / N, x, y);
            L.albedo.set(x, y, c.col);
            z[y * N + x] = glm::clamp(c.z, 0.0f, RELIEF_DEPTH);
        }
    fillRelief(L, z);
    return L;
}

// A user photo (assets/textures/facade.png) replaces the plaster layer. Its alpha says what is glass
// (see README.txt), and the relief is derived from that: wall in front, frame behind, glass deepest.
inline LayerImages layerFromPhoto(const unsigned char* px, int w, int h) {
    const int N = FACADE_RES;
    LayerImages L;
    std::vector<float> z(N * N);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float fx = (x + 0.5f) / N * w - 0.5f, fy = (y + 0.5f) / N * h - 0.5f;          // bilinear resample
            int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
            float tx = fx - x0, ty = fy - y0;
            glm::vec4 c(0);
            for (int k = 0; k < 4; ++k) {
                int sx = ((x0 + (k & 1)) % w + w) % w, sy = ((y0 + (k >> 1)) % h + h) % h;
                const unsigned char* p = &px[(size_t(sy) * w + sx) * 4];
                float wgt = ((k & 1) ? tx : 1 - tx) * ((k >> 1) ? ty : 1 - ty);
                c += wgt * glm::vec4(p[0], p[1], p[2], p[3]) / 255.0f;
            }
            L.albedo.set(x, y, c);
            z[y * N + x] = c.a < 0.3f ? 0.22f : (c.a < 0.8f ? 0.15f : 0.06f);
        }
    fillRelief(L, z);
    return L;
}

inline Image grass() {
    const int N = 512;
    Image im(N, N);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float u = (float)x / N, v = (float)y / N;
            float big = fbm(u, v, 4, 4, 21), blade = hash(x, y, 5);
            glm::vec3 dry(0.50f, 0.50f, 0.30f), lush(0.30f, 0.48f, 0.22f);
            glm::vec3 c = glm::mix(lush, dry, glm::smoothstep(0.45f, 0.75f, big));
            c *= 0.88f + 0.24f * blade;
            im.set(x, y, glm::vec4(c, 1));
        }
    return im;
}

inline Image asphalt() {
    const int N = 256;
    Image im(N, N);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float u = (float)x / N, v = (float)y / N;
            float n = fbm(u, v, 8, 4, 31), grain = hash(x, y, 7);
            float g = 0.85f + 0.2f * n + (grain > 0.93f ? 0.25f : 0.0f) - (grain < 0.05f ? 0.2f : 0.0f);
            im.set(x, y, glm::vec4(glm::vec3(g), 1));
        }
    return im;
}

inline Image paving() {
    const int N = 256;
    Image im(N, N);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float u = (float)x / N * 4, v = (float)y / N * 4;      // 4 x 4 tiles
            int row = (int)v;
            float uu = u + (row % 2) * 0.5f;                       // running bond pattern
            float fu = uu - std::floor(uu), fv = v - std::floor(v);
            float grout = (fu < 0.04f || fv < 0.06f) ? 0.65f : 1.0f;
            float tileShade = 0.9f + 0.2f * hash((int)std::floor(uu), row, 3);
            float n = fbm((float)x / N, (float)y / N, 16, 3, 41);
            im.set(x, y, glm::vec4(glm::vec3(grout * tileShade * (0.9f + 0.2f * n)), 1));
        }
    return im;
}

inline Image roof() {
    const int N = 256;
    Image im(N, N);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float u = (float)x / N, v = (float)y / N;
            float stain = fbm(u, v, 3, 5, 51), n = hash(x, y, 9);
            float g = 0.95f - 0.35f * glm::smoothstep(0.55f, 0.85f, stain) + 0.08f * n;
            im.set(x, y, glm::vec4(glm::vec3(g), 1));
        }
    return im;
}

// ---------------------------------------------------------------- upload
inline GLuint upload(const unsigned char* px, int w, int h) {
    GLuint id;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glGenerateMipmap(GL_TEXTURE_2D);                                    // mip-mapping
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);   // trilinear
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GLfloat maxAniso = 0;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &maxAniso);
    if (glGetError() == GL_NO_ERROR && maxAniso > 1)
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, std::min(8.0f, maxAniso));
    glGetError();
    return id;
}

// A 2D texture array (all layers the same size), mip-mapped, repeating.
inline GLuint uploadArray(const std::vector<const Image*>& layers) {
    GLuint id;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D_ARRAY, id);
    int w = layers[0]->w, h = layers[0]->h;
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, w, h, (GLsizei)layers.size(), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    for (size_t i = 0; i < layers.size(); ++i)
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, (GLint)i, w, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, layers[i]->px.data());
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GLfloat maxAniso = 0;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &maxAniso);
    if (glGetError() == GL_NO_ERROR && maxAniso > 1)
        glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY, std::min(8.0f, maxAniso));
    glGetError();
    return id;
}

// Load assets/textures/<name>.png if present, otherwise use the generated image.
inline GLuint loadOrGenerate(const std::string& dir, const std::string& name, Image (*gen)()) {
    std::string path = dir + name + ".png";
    int w, h, n;
    stbi_set_flip_vertically_on_load(1);
    unsigned char* data = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (data) {
        std::printf("Texture %s loaded from %s\n", name.c_str(), path.c_str());
        GLuint id = upload(data, w, h);
        stbi_image_free(data);
        return id;
    }
    Image im = gen();
    return upload(im.px.data(), im.w, im.h);
}

struct Set {
    GLuint facade = 0, facadeRelief = 0;            // GL_TEXTURE_2D_ARRAY, FACADE_LAYERS layers each
    GLuint grass = 0, asphalt = 0, paving = 0, roof = 0;
    void create(const std::string& dir) {
        std::vector<LayerImages> L;
        L.reserve(FACADE_LAYERS);
        int w, h, n;
        stbi_set_flip_vertically_on_load(1);
        unsigned char* photo = stbi_load((dir + "facade.png").c_str(), &w, &h, &n, 4);
        if (photo) {
            std::printf("Texture facade loaded from %sfacade.png\n", dir.c_str());
            L.push_back(layerFromPhoto(photo, w, h));
            stbi_image_free(photo);
        } else L.push_back(makeLayer(plasterCell));
        L.push_back(makeLayer(brickCell));
        L.push_back(makeLayer(stoneCell));
        L.push_back(makeLayer(curtainCell));
        std::vector<const Image*> alb, rel;
        for (const LayerImages& l : L) { alb.push_back(&l.albedo); rel.push_back(&l.relief); }
        facade = uploadArray(alb);
        facadeRelief = uploadArray(rel);
        grass = loadOrGenerate(dir, "grass", tex::grass);
        asphalt = loadOrGenerate(dir, "asphalt", tex::asphalt);
        paving = loadOrGenerate(dir, "paving", tex::paving);
        roof = loadOrGenerate(dir, "roof", tex::roof);
    }
};

} // namespace tex
