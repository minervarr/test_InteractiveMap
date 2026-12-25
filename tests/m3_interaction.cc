// M3 probe: hit-testing, camera math, and the selection colours, headlessly.
//
//   - clicks land on the visual country (France, Germany, Lesotho, Russia…);
//   - Lesotho wins inside South Africa's hole;
//   - zoom_at keeps the point under the cursor fixed;
//   - pan clamps so the projection cannot leave the window;
//   - A/B fills and the hover outline render as specified.
//
// Writes m3_selection.ppm. Exit 77 when headless is unavailable.

#include "asset_reader.hh"
#include "canvas.hh"
#include "headless.hh"
#include "renderer.hh"

#include "app.hh"
#include "geo.hh"
#include "image_io.hh"
#include "ui.hh"
#include "world.hh"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef M3_ASSET_ROOT
#define M3_ASSET_ROOT ""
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
        std::fprintf(stderr, "m3: %s at (%d,%d) = %d,%d,%d, want %d,%d,%d\n",
                     what, x, y, got.r, got.g, got.b, want.r, want.g, want.b);
        return 1;
    }
    return 0;
}

int find_iso(const World& w, const char* iso) {
    for (std::size_t i = 0; i < w.countries.size(); ++i)
        if (w.countries[i].iso3 == iso) return int(i);
    return -1;
}

}  // namespace

int main() {
    if (!headless_surface_supported()) {
        std::fprintf(stderr, "m3: no headless surface\n");
        return 77;
    }

    RootReader assets;
    assets.root = M3_ASSET_ROOT;
    std::vector<uint8_t> bytes;
    if (!assets.read("data/ne_110m_admin_0_countries.geojson", bytes)) {
        std::fprintf(stderr, "m3: geometry missing under %s\n", assets.root.c_str());
        return 77;
    }

    World world;
    std::string error;
    if (!world.loadGeoJSON(
            std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
            error)) {
        std::fprintf(stderr, "m3: %s\n", error.c_str());
        return 1;
    }

    int failures = 0;
    const uint32_t W = 1280, H = 800;

    Camera camera;
    camera.set_window(W, H);
    ScreenWorld projected;
    project_world(world, camera.view(), projected);

    View v = camera.view();
    auto screen = [&](double lon, double lat, float& x, float& y) {
        double px = 0, py = 0;
        geo::project(lon, lat, px, py);
        x = v.sx(px);
        y = v.sy(py);
    };

    struct HitCase { double lon, lat; const char* iso; const char* what; };
    const HitCase hits[] = {
        {  2.35, 48.85, "FRA", "Paris -> France" },
        { 10.45, 51.10, "DEU", "central Germany -> Germany" },
        { 28.23, -29.55, "LSO", "Lesotho -> Lesotho (inside SA's hole)" },
        { 24.00, -30.50, "ZAF", "inland South Africa -> South Africa" },
        { 37.60, 55.75, "RUS", "Moscow -> Russia" },
        { -100.0, 40.0, "USA", "central USA -> United States" },
        { -58.4, -34.6, "ARG", "Buenos Aires province -> Argentina" },
    };
    for (const HitCase& h : hits) {
        float x = 0, y = 0;
        screen(h.lon, h.lat, x, y);
        const int idx = country_at(projected, x, y);
        const std::string got = idx >= 0 ? world.countries[std::size_t(idx)].iso3 : "-";
        if (got != h.iso) {
            std::fprintf(stderr, "m3: hit %s at (%.0f,%.0f) = %s, want %s\n",
                         h.what, x, y, got.c_str(), h.iso);
            ++failures;
        }
    }
    {
        float x = 0, y = 0;
        screen(-30.0, -40.0, x, y);
        if (country_at(projected, x, y) != -1) {
            std::fprintf(stderr, "m3: South Atlantic hit a country\n");
            ++failures;
        }
    }

    // HiDPI contract: Wayland delivers pointer positions in logical units
    // while everything here is in buffer pixels. Apply the single conversion
    // point to a scale-2 session and the same Paris click must still hit
    // France, and the logical pointer must still land inside the panel.
    {
        const int32_t scale = 2;
        float bx = 0, by = 0;
        screen(2.35, 48.85, bx, by);
        const float lx = bx / float(scale), ly = by / float(scale);
        if (std::fabs(buffer_coord(lx, scale) - bx) > 1e-3f ||
            std::fabs(buffer_coord(ly, scale) - by) > 1e-3f) {
            std::fprintf(stderr, "m3: scale-2 pointer conversion changed the point\n");
            ++failures;
        }
        const int hit = country_at(projected, buffer_coord(lx, scale),
                                   buffer_coord(ly, scale));
        if (hit != find_iso(world, "FRA")) {
            std::fprintf(stderr, "m3: scale-2 Paris hit %s, want FRA\n",
                         hit >= 0 ? world.countries[std::size_t(hit)].iso3.c_str()
                                  : "-");
            ++failures;
        }
        const Rect pr = panel_rect(W, H);
        const float plx = (pr.x + 20.0f) / float(scale);
        const float ply = (pr.y + 20.0f) / float(scale);
        if (!point_in_panel(buffer_coord(plx, scale),
                            buffer_coord(ply, scale), W, H)) {
            std::fprintf(stderr, "m3: scale-2 pointer left the panel\n");
            ++failures;
        }
    }

    // Zoom about the cursor: the projected point under it must not move.
    {
        const View before = camera.view();
        // Keep the cursor away from the pan limit: at the vertical centre the
        // point stays fixed without clamping.
        const double px = (500.0 - before.ox) / before.scale;
        const double py = (before.oy - 400.0) / before.scale;
        camera.zoom_at(1.5f, 500.0f, 400.0f);
        const View after = camera.view();
        if (std::fabs(after.scale / before.scale - 1.5f) > 1e-4f) {
            std::fprintf(stderr, "m3: zoom scale %.4f, want 1.5x\n",
                         after.scale / before.scale);
            ++failures;
        }
        if (std::fabs(after.sx(px) - 500.0) > 0.02 ||
            std::fabs(after.sy(py) - 400.0) > 0.02) {
            std::fprintf(stderr, "m3: zoom moved the cursor point to %.2f,%.2f\n",
                         after.sx(px), after.sy(py));
            ++failures;
        }
    }

    // Pan clamp: at zoom 1.5 the map is larger than the window, so a huge pan
    // must stop with the projection covering the window, not past it.
    {
        camera.pan_by(1e6f, 1e6f);
        const View pv = camera.view();
        const float spanX = float(2.0 * geo::kMaxX) * pv.scale;
        const float spanY = float(2.0 * geo::kMaxY) * pv.scale;
        const float left = pv.ox - spanX * 0.5f;
        const float right = pv.ox + spanX * 0.5f;
        const float top  = pv.oy - spanY * 0.5f;
        const float bottom = pv.oy + spanY * 0.5f;
        // The map is wider than the 848 px map area, so at max pan it must
        // still cover that area; vertically it is shorter, so it must stay
        // inside the window instead.
        const float areaW = 848.0f;
        if (left > 0.5f || right < areaW - 0.5f) {
            std::fprintf(stderr, "m3: pan clamp left a horizontal gap %.1f..%.1f\n",
                         left, right);
            ++failures;
        }
        if (top < -0.5f || bottom > float(H) + 0.5f) {
            std::fprintf(stderr, "m3: pan clamp left the window %.1f..%.1f\n",
                         top, bottom);
            ++failures;
        }
        camera.reset();
    }

    const Color bg    { 1.0f, 1.0f, 1.0f, 1.0f };
    const Color land  { 0.851f, 0.867f, 0.890f, 1.0f };
    const Color fillA { 0.949f, 0.714f, 0.294f, 1.0f };
    const Color fillB { 0.435f, 0.624f, 0.847f, 1.0f };
    const Color ink   { 0.106f, 0.106f, 0.106f, 1.0f };
    const Rgb bg8 = to8(bg), land8 = to8(land), a8 = to8(fillA), b8 = to8(fillB);

    try {
        HeadlessSurfaceProvider surface(W, H);
        Renderer renderer(surface, assets, 3);
        renderer.setPresentEnabled(false);

        project_world(world, camera.view(), projected);
        const int a = find_iso(world, "FRA");
        const int b = find_iso(world, "DEU");
        const int hover = find_iso(world, "ITA");
        if (a < 0 || b < 0 || hover < 0) {
            std::fprintf(stderr, "m3: France/Germany/Italy missing\n");
            return 1;
        }

        std::vector<float> curves, front;
        Canvas canvas(curves, W, H, 0, 0, 0, 0);
        canvas.clear(bg);
        draw_fills_select(canvas, projected, a, b, land, fillA, fillB);
        canvas.useFrontShapes(&front);
        draw_borders(canvas, projected, 0.7f, ink);
        stroke_country(canvas, projected.countries[std::size_t(hover)], 2.0f, ink);
        stroke_country(canvas, projected.countries[std::size_t(a)], 2.6f, ink);
        stroke_country(canvas, projected.countries[std::size_t(b)], 2.6f, ink);
        canvas.useFrontShapes(nullptr);

        renderer.draw(curves, 0, {}, {}, {}, {}, front);

        Frame f;
        if (!renderer.readbackLastFrame(f.rgba, f.w, f.h))
            throw std::runtime_error("readback failed");
        const Rgb raw = f.at(5, 5);
        f.bgra = std::abs(raw.r - bg8.b) + std::abs(raw.b - bg8.r)
               < std::abs(raw.r - bg8.r) + std::abs(raw.b - bg8.b);

        int x = 0, y = 0;
        float fx = 0, fy = 0;
        screen(2.35, 48.85, fx, fy); x = int(std::lround(fx)); y = int(std::lround(fy));
        failures += check(f, x, y, a8, "France painted as selection A");
        screen(10.45, 51.10, fx, fy); x = int(std::lround(fx)); y = int(std::lround(fy));
        failures += check(f, x, y, b8, "Germany painted as selection B");
        screen(12.5, 42.5, fx, fy); x = int(std::lround(fx)); y = int(std::lround(fy));
        failures += check(f, x, y, land8, "Italy hovered but not selected");
        screen(-30.0, -40.0, fx, fy); x = int(std::lround(fx)); y = int(std::lround(fy));
        failures += check(f, x, y, bg8, "ocean stays background");

        if (!write_ppm("m3_selection.ppm", f.rgba.data(), f.w, f.h, f.bgra)) {
            std::fprintf(stderr, "m3: cannot write m3_selection.ppm\n");
            ++failures;
        }

        if (failures != 0) {
            std::fprintf(stderr, "m3: %d check(s) failed\n", failures);
            return 1;
        }
        std::printf("m3: ok\n");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "m3: %s\n", e.what());
        return 1;
    }
}
