// M2 probe: the real Natural Earth map, rendered headlessly at the exact
// calibration of Equal-Earth-Outline.svg (1224×792, 206.4 px/unit, centre
// 611.85/409.15). Writes m2_map.ppm for the visual overlay.
//
// Checks:
//   - the welded dataset has the expected counts;
//   - South Africa's Lesotho hole lets the underlying Lesotho fill show;
//   - ocean stays background; land is filled;
//   - winding tiles stay under the shader's 1024-curve limit at 1224×792 and
//     at 1920×1080.
// Exit 77 when headless is unavailable.

#include "asset_reader.hh"
#include "canvas.hh"
#include "headless.hh"
#include "renderer.hh"

#include "app.hh"
#include "geo.hh"
#include "image_io.hh"
#include "world.hh"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef M2_ASSET_ROOT
#define M2_ASSET_ROOT ""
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

int check(const Frame& f, int x, int y, Rgb want, const char* what) {
    const Rgb got = f.at(uint32_t(x), uint32_t(y));
    if (!near(got, want, 12)) {
        std::fprintf(stderr, "m2_map: %s at (%d,%d) = %d,%d,%d, want %d,%d,%d\n",
                     what, x, y, got.r, got.g, got.b, want.r, want.g, want.b);
        return 1;
    }
    return 0;
}

const Country* find_iso(const World& w, const char* iso) {
    for (const Country& c : w.countries)
        if (c.iso3 == iso) return &c;
    return nullptr;
}

}  // namespace

int main() {
    if (!headless_surface_supported()) {
        std::fprintf(stderr, "m2_map: no headless surface\n");
        return 77;
    }

    RootReader assets;
    assets.root = M2_ASSET_ROOT;
    std::vector<uint8_t> bytes;
    if (!assets.read("data/ne_110m_admin_0_countries.geojson", bytes)) {
        std::fprintf(stderr, "m2_map: geometry missing under %s\n", assets.root.c_str());
        return 77;
    }

    World world;
    std::string error;
    if (!world.loadGeoJSON(
            std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
            error)) {
        std::fprintf(stderr, "m2_map: %s\n", error.c_str());
        return 1;
    }

    int failures = 0;
    if (world.countries.size() != 177) {
        std::fprintf(stderr, "m2_map: %zu countries, want 177\n", world.countries.size());
        ++failures;
    }
    if (world.ringCount != 289) {
        std::fprintf(stderr, "m2_map: %zu rings, want 289\n", world.ringCount);
        ++failures;
    }
    // 10,654 in the GeoJSON counts each ring's repeated closing vertex; the
    // loader drops those, one per ring.
    if (world.vertexCount + world.ringCount != 10654) {
        std::fprintf(stderr, "m2_map: %zu vertices (+%zu closures), want 10654\n",
                     world.vertexCount, world.ringCount);
        ++failures;
    }

    const Color bg   { 1.0f, 1.0f, 1.0f, 1.0f };
    const Color land { 0.851f, 0.867f, 0.890f, 1.0f };
    const Color red  { 0.85f, 0.20f, 0.25f, 1.0f };
    const Color ink  { 0.106f, 0.106f, 0.106f, 1.0f };
    const Rgb bg8 = to8(bg), land8 = to8(land), red8 = to8(red);

    try {
        const uint32_t W = 1224, H = 792;
        HeadlessSurfaceProvider surface(W, H);
        Renderer renderer(surface, assets, 3);
        renderer.setPresentEnabled(false);

        const View view = svg_calibrated_view();
        ScreenWorld projected;
        project_world(world, view, projected);

        std::vector<float> curves, front;
        Canvas canvas(curves, W, H, 0, 0, 0, 0);
        canvas.clear(bg);

        // South Africa in red, every other country in land grey. It must be
        // drawn INSTEAD of the grey fill, not on top: a second coincident ring
        // with the same winding sign is a tie the colour rule resolves to the
        // first-emitted fill. The Lesotho hole must let Lesotho's fill show.
        const Country* zaf = find_iso(world, "ZAF");
        const Country* lso = find_iso(world, "LSO");
        std::size_t zafIndex = SIZE_MAX;
        if (zaf) zafIndex = std::size_t(zaf - world.countries.data());
        if (!zaf || !lso) {
            std::fprintf(stderr, "m2_map: missing South Africa or Lesotho\n");
            ++failures;
        }
        draw_fills_select(canvas, projected, int(zafIndex), -1, land, red, red);

        canvas.useFrontShapes(&front);
        draw_borders(canvas, projected, 0.7f, ink);
        canvas.useFrontShapes(nullptr);

        renderer.draw(curves, 0, {}, {}, {}, {}, front);

        Frame f;
        if (!renderer.readbackLastFrame(f.rgba, f.w, f.h))
            throw std::runtime_error("readback failed");
        const Rgb raw = f.at(5, 5);
        f.bgra = std::abs(raw.r - bg8.b) + std::abs(raw.b - bg8.r)
               < std::abs(raw.r - bg8.r) + std::abs(raw.b - bg8.b);

        // Known points. Cape Town is in South Africa; Lesotho's centre must be
        // land-coloured, not red; the South Atlantic is background.
        auto screen = [&](double lon, double lat, int& x, int& y) {
            double px = 0, py = 0;
            geo::project(lon, lat, px, py);
            x = int(std::lround(view.sx(px)));
            y = int(std::lround(view.sy(py)));
        };
        int x = 0, y = 0;
        screen(22.0, -30.5, x, y);
        failures += check(f, x, y, red8, "inland South Africa");
        screen(28.23, -29.55, x, y);
        failures += check(f, x, y, land8, "Lesotho shows through the hole");
        screen(-30.0, -40.0, x, y);
        failures += check(f, x, y, bg8, "South Atlantic is background");

        const TilePressure tp = tile_pressure(curves, W, H);
        std::printf("m2_map: %ux%u, %u winding records, max %u/tile, %u over 1024; "
                    "SDF max %u/tile\n",
                    W, H, tp.windingRecords, tp.maxCurves, tp.overLimitTiles,
                    tp.maxSdf);
        if (tp.overLimitTiles != 0 || tp.overLimitSdfTiles != 0) ++failures;

        // Also measure the resize case now: no need to draw it, the curve
        // buffer is scale-dependent only through the view, so re-project at
        // 1920×1080 and run the tiler replica on that buffer.
        {
            const View v2 = fit_view(1920, 1080);
            ScreenWorld pw2;
            project_world(world, v2, pw2);
            std::vector<float> curves2;
            Canvas c2(curves2, 1920, 1080, 0, 0, 0, 0);
            c2.clear(bg);
            draw_fills(c2, pw2, land);
            const TilePressure tp2 = tile_pressure(curves2, 1920, 1080);
            std::printf("m2_map: 1920x1080 fit, max %u/tile, %u over 1024; "
                        "SDF max %u/tile\n",
                        tp2.maxCurves, tp2.overLimitTiles, tp2.maxSdf);
            if (tp2.overLimitTiles != 0 || tp2.overLimitSdfTiles != 0) ++failures;
        }

        if (!write_ppm("m2_map.ppm", f.rgba.data(), f.w, f.h, f.bgra)) {
            std::fprintf(stderr, "m2_map: cannot write m2_map.ppm\n");
            ++failures;
        }

        if (failures != 0) {
            std::fprintf(stderr, "m2_map: %d check(s) failed\n", failures);
            return 1;
        }
        std::printf("m2_map: ok\n");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "m2_map: %s\n", e.what());
        return 1;
    }
}
