// M1 probe: proves the fill / border primitives headlessly, through the real
// shader and swapchain. No window is opened.
//
// Checks:
//   1. Two adjacent squares keep their own colour with the emission order
//      reversed — the D11 shared-border tie.
//   2. A concave outline fills correctly (no triangulation).
//   3. A hole wound opposite the outer ring stays empty (nonzero winding).
//   4. An enclave drawn inside that hole fills correctly.
//   5. Borders in frontShapeVerts draw above the fills, not under them.
//
// Also writes PPMs next to the working directory for visual inspection.
// Exit 77 when the machine cannot run it (no headless surface, no shaders).

#include "asset_reader.hh"
#include "canvas.hh"
#include "headless.hh"
#include "renderer.hh"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef M1_ASSET_ROOT
#define M1_ASSET_ROOT ""
#endif

namespace {

struct RootReader : AssetReader {
    std::string root;
    bool read(const char* path, std::vector<uint8_t>& out) override {
        std::string full = path;
        if (path[0] != '/') full = root + path;
        FILE* f = std::fopen(full.c_str(), "rb");
        if (!f) return false;
        std::fseek(f, 0, SEEK_END);
        long n = std::ftell(f);
        if (n < 0) { std::fclose(f); return false; }
        std::fseek(f, 0, SEEK_SET);
        out.resize(static_cast<size_t>(n));
        size_t got = std::fread(out.data(), 1, out.size(), f);
        std::fclose(f);
        return got == out.size();
    }
};

struct Rgb { int r, g, b; };

Rgb to8(const Color& c) {
    return { (int)std::lround(c.r * 255.0f),
             (int)std::lround(c.g * 255.0f),
             (int)std::lround(c.b * 255.0f) };
}

int near(Rgb a, Rgb b, int tol) {
    return std::abs(a.r - b.r) <= tol && std::abs(a.g - b.g) <= tol
        && std::abs(a.b - b.b) <= tol;
}

struct Frame {
    std::vector<uint8_t> rgba;
    uint32_t w = 0, h = 0;
    bool bgra = false;
    Rgb at(uint32_t x, uint32_t y) const {
        const uint8_t* p = rgba.data() + (size_t)(y * w + x) * 4;
        if (bgra) return { p[2], p[1], p[0] };
        return { p[0], p[1], p[2] };
    }
};

int check_tol(const Frame& f, uint32_t x, uint32_t y, Rgb want, int tol,
              const char* what) {
    const Rgb got = f.at(x, y);
    if (!near(got, want, tol)) {
        std::fprintf(stderr, "m1_fill: %s at (%u,%u) = %d,%d,%d, want %d,%d,%d\n",
                     what, x, y, got.r, got.g, got.b, want.r, want.g, want.b);
        return 1;
    }
    return 0;
}

int check(const Frame& f, uint32_t x, uint32_t y, Rgb want, const char* what) {
    return check_tol(f, x, y, want, 10, what);
}

bool write_ppm(const char* path, const Frame& f) {
    FILE* fp = std::fopen(path, "wb");
    if (!fp) return false;
    std::fprintf(fp, "P6\n%u %u\n255\n", f.w, f.h);
    for (uint32_t y = 0; y < f.h; ++y)
        for (uint32_t x = 0; x < f.w; ++x) {
            Rgb c = f.at(x, y);
            std::fputc(c.r, fp); std::fputc(c.g, fp); std::fputc(c.b, fp);
        }
    std::fclose(fp);
    return true;
}

// A ring of screen points, stored without the repeated closing vertex.
struct Ring {
    std::vector<float> xy;
};

Ring rect_ring(float x0, float y0, float x1, float y1) {
    return Ring{{ x0, y0, x1, y0, x1, y1, x0, y1 }};
}

Ring reversed(Ring r) {
    Ring out;
    for (size_t i = r.xy.size(); i >= 2; i -= 2) {
        out.xy.push_back(r.xy[i - 2]);
        out.xy.push_back(r.xy[i - 1]);
    }
    return out;
}

void fill(Canvas& c, const Ring& r, Color col) {
    c.polygon(r.xy.data(), (int)(r.xy.size() / 2), col);
}

void stroke(Canvas& c, const Ring& r, float px, Color col) {
    std::vector<float> closed = r.xy;
    closed.push_back(r.xy[0]);
    closed.push_back(r.xy[1]);
    c.polyline(closed.data(), (int)(closed.size() / 2), px, col);
}

}  // namespace

int main() {
    if (!headless_surface_supported()) {
        std::fprintf(stderr, "m1_fill: no headless surface\n");
        return 77;
    }
    RootReader assets;
    assets.root = M1_ASSET_ROOT;
    {
        std::vector<uint8_t> spv;
        if (!assets.read("shaders/coverage.spv", spv) || spv.empty()) {
            std::fprintf(stderr, "m1_fill: coverage shader missing under %s\n",
                         assets.root.c_str());
            return 77;
        }
    }

    const Color bg    { 0.98f, 0.98f, 0.96f, 1.0f };
    const Color red   { 0.85f, 0.20f, 0.25f, 1.0f };
    const Color blue  { 0.15f, 0.35f, 0.85f, 1.0f };
    const Color grey  { 0.60f, 0.62f, 0.66f, 1.0f };
    const Color green { 0.20f, 0.65f, 0.35f, 1.0f };
    const Color ink   { 0.05f, 0.06f, 0.08f, 1.0f };
    const Rgb bg8 = to8(bg), red8 = to8(red), blue8 = to8(blue),
              grey8 = to8(grey), green8 = to8(green), ink8 = to8(ink);

    try {
        HeadlessSurfaceProvider surface(960, 600);
        Renderer renderer(surface, assets, 3);
        renderer.setPresentEnabled(false);   // one frame: read back before present

        std::vector<float> curves, front;
        Canvas canvas(curves, renderer.width(), renderer.height(),
                      0, 0, 0, 0);

        int failures = 0;

        // One frame holds every case: present is disabled for the readback, and
        // a headless swapchain has only 4 images, so a 5th acquire would block.
        const Ring a = rect_ring(60,  80, 220, 240);
        const Ring b = rect_ring(220, 80, 380, 240);
        const Ring c = rect_ring(460, 80, 620, 240);
        const Ring d = rect_ring(620, 80, 780, 240);

        // Pair 1 emitted A then B; pair 2 emitted D then C. Same colours inside.
        const Ring cshape = {{
            60, 340,  300, 340,  300, 600,  240, 600,
            240, 420,  120, 420,  120, 600,   60, 600
        }};
        const Ring outer   = rect_ring(420, 340, 760, 600);
        const Ring hole1   = reversed(rect_ring(500, 400, 570, 500));
        const Ring hole2   = reversed(rect_ring(620, 400, 700, 500));
        const Ring enclave = rect_ring(640, 430, 680, 470);

        canvas.clear(bg);
        fill(canvas, a, red);  fill(canvas, b, blue);
        fill(canvas, d, blue); fill(canvas, c, red);
        fill(canvas, cshape, grey);
        {   // one call: a hole is a contour of its outer ring's draw group
            std::vector<float> xy;
            int lens[3];
            int n = 0;
            for (const Ring* r : {&outer, &hole1, &hole2}) {
                xy.insert(xy.end(), r->xy.begin(), r->xy.end());
                lens[n++] = int(r->xy.size() / 2);
            }
            canvas.fillPolygons(xy.data(), lens, 3, grey);
        }
        fill(canvas, enclave, green);

        canvas.useFrontShapes(&front);
        stroke(canvas, a, 1.5f, ink);
        stroke(canvas, b, 1.5f, ink);
        stroke(canvas, a, 3.0f, green);    // selection above the fill
        stroke(canvas, c, 1.5f, ink);
        stroke(canvas, d, 1.5f, ink);
        canvas.useFrontShapes(nullptr);

        renderer.draw(curves, 0, {}, {}, {}, {}, front);

        Frame f;
        if (!renderer.readbackLastFrame(f.rgba, f.w, f.h))
            throw std::runtime_error("readback failed");
        const Rgb raw = f.at(5, 5);
        f.bgra = std::abs(raw.r - bg8.b) + std::abs(raw.b - bg8.r)
               < std::abs(raw.r - bg8.r) + std::abs(raw.b - bg8.b);

        failures += check(f, 140, 160, red8,   "order A,B: inside A");
        failures += check(f, 300, 160, blue8,  "order A,B: inside B");
        failures += check(f, 540, 160, red8,   "order B,A: inside A");
        failures += check(f, 700, 160, blue8,  "order B,A: inside B");

        failures += check(f, 90,  500, grey8,  "concave: left leg filled");
        failures += check(f, 270, 500, grey8,  "concave: right leg filled");
        failures += check(f, 180, 500, bg8,    "concave: mouth is empty");

        failures += check(f, 460, 560, grey8,  "hole: outer material");
        failures += check(f, 535, 450, bg8,    "hole: empty hole stays empty");
        failures += check(f, 590, 450, grey8,  "hole: material between holes");
        failures += check(f, 660, 450, green8, "hole: enclave fills the hole");

        failures += check(f, 60,  160, green8, "border: selection above fill");
        failures += check_tol(f, 620, 160, ink8, 18, "border: shared edge visible");
        failures += check(f, 140, 160, red8,   "border: fill visible");

        write_ppm("m1_sheet.ppm", f);

        if (failures != 0) {
            std::fprintf(stderr, "m1_fill: %d check(s) failed\n", failures);
            return 1;
        }
        std::printf("m1_fill: ok\n");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "m1_fill: %s\n", e.what());
        return 1;
    }
}
