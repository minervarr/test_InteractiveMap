// M4/M5 probe: the joined dataset and the data panel.
//
//   - 29 indicators loaded, coverage in the documented range;
//   - France/Germany/Kosovo join through the WB codes, Taiwan/Antarctica fall
//     back to Natural Earth and are marked as estimates;
//   - no World Bank aggregate leaks in;
//   - compact/fixed formatting and negative-zero cleanup;
//   - the comparison panel and hover tooltip render with real text.
//
// Writes m4_panel.ppm. Exit 77 when headless is unavailable.

#include "asset_reader.hh"
#include "canvas.hh"
#include "text_atlas.hh"
#include "font_assets.hh"
#include "text_canvas.hh"
#include "headless.hh"
#include "raster_font.hh"
#include "renderer.hh"

#include "app.hh"
#include "data.hh"
#include "geo.hh"
#include "format.hh"
#include "image_io.hh"
#include "ui.hh"
#include "world.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef M4_ASSET_ROOT
#define M4_ASSET_ROOT ""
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

int check_tol(const Frame& f, int x, int y, Rgb want, int tol,
              const char* what) {
    const Rgb got = f.at(uint32_t(x), uint32_t(y));
    if (!near(got, want, tol)) {
        std::fprintf(stderr, "m4: %s at (%d,%d) = %d,%d,%d, want %d,%d,%d\n",
                     what, x, y, got.r, got.g, got.b, want.r, want.g, want.b);
        return 1;
    }
    return 0;
}

int check(const Frame& f, int x, int y, Rgb want, const char* what) {
    return check_tol(f, x, y, want, 12, what);
}

int find_iso(const World& w, const char* iso) {
    for (std::size_t i = 0; i < w.countries.size(); ++i)
        if (w.countries[i].iso3 == iso) return int(i);
    return -1;
}

int expect_str(const std::string& got, const char* want, const char* what) {
    if (got != want) {
        std::fprintf(stderr, "m4: %s = \"%s\", want \"%s\"\n",
                     what, got.c_str(), want);
        return 1;
    }
    return 0;
}

}  // namespace

int main() {
    if (!headless_surface_supported()) {
        std::fprintf(stderr, "m4: no headless surface\n");
        return 77;
    }

    RootReader assets;
    assets.root = M4_ASSET_ROOT;
    std::vector<uint8_t> bytes;
    if (!assets.read("data/ne_110m_admin_0_countries.geojson", bytes)) {
        std::fprintf(stderr, "m4: geometry missing under %s\n", assets.root.c_str());
        return 77;
    }

    World world;
    std::string error;
    if (!world.loadGeoJSON(
            std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
            error)) {
        std::fprintf(stderr, "m4: %s\n", error.c_str());
        return 1;
    }
    DataSet data;
    if (!data.load(assets, world, error)) {
        std::fprintf(stderr, "m4: data: %s\n", error.c_str());
        return 1;
    }

    int failures = 0;
    failures += (data.indicators.size() == 29) ? 0 : 1;
    if (data.indicators.size() != 29) {
        std::fprintf(stderr, "m4: %zu indicators, want 29\n", data.indicators.size());
    }

    int lo = 1 << 30, hi = 0;
    for (int n : data.coverage) { lo = std::min(lo, n); hi = std::max(hi, n); }
    std::printf("m4: coverage %d..%d, NE fallbacks %d in %d countries\n",
                lo, hi, data.neFallbacks, data.neCountries);
    if (lo < 90 || hi > 177) {
        std::fprintf(stderr, "m4: coverage out of range\n");
        ++failures;
    }
    if (data.coverage[ind::Population] != 170) {
        std::fprintf(stderr, "m4: population coverage %d, want 170\n",
                     data.coverage[ind::Population]);
        ++failures;
    }

    const int fra = find_iso(world, "FRA");
    const int deu = find_iso(world, "DEU");
    const int kos = find_iso(world, "KOS");
    const int twn = find_iso(world, "TWN");
    const int ata = find_iso(world, "ATA");
    const int ita = find_iso(world, "ITA");
    if (fra < 0 || deu < 0 || kos < 0 || twn < 0 || ata < 0 || ita < 0) {
        std::fprintf(stderr, "m4: a test country is missing\n");
        return 1;
    }

    struct Case { int c; int ind; ValueSource src; int year; double value; const char* what; };
    const Case cases[] = {
        { fra, ind::Population, ValueSource::WorldBank,  2025, 68720337.0, "France population" },
        { deu, ind::Population, ValueSource::WorldBank,  2025, 83491249.0, "Germany population" },
        { kos, ind::Population, ValueSource::WorldBank,  2025, 1576876.0,  "Kosovo joins via XKX" },
        { twn, ind::Population, ValueSource::NEEstimate, 2020, 23568378.0, "Taiwan NE fallback" },
        { ata, ind::Population, ValueSource::NEEstimate, 2019, 4490.0,     "Antarctica NE fallback" },
    };
    for (const Case& c : cases) {
        const Value& v = data.get(c.c, c.ind);
        if (v.source != c.src || v.year != c.year ||
            std::fabs(v.number - c.value) > 1.0) {
            std::fprintf(stderr,
                "m4: %s = %.0f (%d, source %d), want %.0f (%d, source %d)\n",
                c.what, v.number, v.year, int(v.source),
                c.value, c.year, int(c.src));
            ++failures;
        }
    }

    // The seven countries with no World Bank series at all must fall back to
    // NE population, and say so.
    const char* noWb[] = { "ATA", "ATF", "CYN", "ESH", "FLK", "SOL", "TWN" };
    for (const char* iso : noWb) {
        const int idx = find_iso(world, iso);
        if (idx < 0) {
            std::fprintf(stderr, "m4: %s missing from the map\n", iso);
            ++failures;
            continue;
        }
        const Value& v = data.get(idx, ind::Population);
        if (v.source != ValueSource::NEEstimate) {
            std::fprintf(stderr, "m4: %s population is not an NE estimate\n", iso);
            ++failures;
        }
    }

    const Value& fraDebt = data.get(fra, ind::GovernmentDebt);
    if (fraDebt.has()) {
        std::fprintf(stderr, "m4: France debt should be missing (WB has none)\n");
        ++failures;
    }
    const Value& deuDebt = data.get(deu, ind::GovernmentDebt);
    if (!deuDebt.has() || deuDebt.year != 1990) {
        std::fprintf(stderr, "m4: Germany debt year %d, want 1990 (the latest WB has)\n",
                     deuDebt.year);
        ++failures;
    }

    if (find_iso(world, "AFE") >= 0) {
        std::fprintf(stderr, "m4: World Bank aggregate leaked into the map\n");
        ++failures;
    }

    if (std::fabs(world.countries[std::size_t(fra)].areaKm2 - 643000.0) > 15000.0) {
        std::fprintf(stderr, "m4: France polygon area %.0f km2\n",
                     world.countries[std::size_t(fra)].areaKm2);
        ++failures;
    }

    failures += expect_str(format_compact(68720337.0), "68.7M", "compact population");
    failures += expect_str(format_value(data.indicators[ind::Population], 68720337.0),
                           "68.7M", "format_value population");
    failures += expect_str(format_value(data.indicators[ind::PopulationGrowth], -0.04),
                           "0.0", "negative zero is cleaned");
    failures += expect_str(format_delta(data.indicators[ind::PopulationGrowth], -0.3),
                           "-0.3 pp", "delta keeps a meaningful sign");

    const Color bg    { 1.0f, 1.0f, 1.0f, 1.0f };
    const Color land  { 0.851f, 0.867f, 0.890f, 1.0f };
    const Color fillA { 0.949f, 0.714f, 0.294f, 1.0f };
    const Color fillB { 0.435f, 0.624f, 0.847f, 1.0f };
    const Color ink   { 0.106f, 0.106f, 0.106f, 1.0f };
    const Color panel{ 0.984f, 0.980f, 0.965f, 1.0f };
    const Rgb bg8 = to8(bg), a8 = to8(fillA), b8 = to8(fillB),
              panel8 = to8(panel);

    try {
        const uint32_t W = 1280, H = 800;
        HeadlessSurfaceProvider surface(W, H);
        Renderer renderer(surface, assets, 3);
        renderer.setPresentEnabled(false);

        RasterFont font;
        VfeAssets fontAssets(assets);
        if (!font.open(fontAssets, "fonts/InterVariable.ttf")) {
            std::fprintf(stderr, "m4: font open failed\n");
            return 77;
        }
        std::vector<uint32_t> cps;
        for (uint32_t cp = 0x20; cp <= 0xFF; ++cp) cps.push_back(cp);
        (void)font.ensureGlyphs(cps, { 10, 11, 12, 13, 19, 22, 24 });
        vce::uploadTextAtlas(renderer, font);

        Camera camera;
        camera.set_window(W, H);
        ScreenWorld projected;
        project_world(world, camera.view(), projected);

        const View v = camera.view();
        auto screen = [&](double lon, double lat, int& x, int& y) {
            double px = 0, py = 0;
            geo::project(lon, lat, px, py);
            x = int(std::lround(v.sx(px)));
            y = int(std::lround(v.sy(py)));
        };

        std::vector<float> curves, front, quads;
        Canvas canvas(curves, W, H, 0, 0, 0, 0);
        TextCanvas::of(canvas).useTextAtlas(&font, &quads);
        canvas.clear(bg);
        draw_fills_select(canvas, projected, fra, deu, land, fillA, fillB);
        canvas.useFrontShapes(&front);
        draw_borders(canvas, projected, 0.7f, ink);
        canvas.useFrontShapes(nullptr);

        Canvas uiCanvas(front, W, H, 0, 0, 0, 0);
        uiCanvas.useFrontShapes(&front);
        TextCanvas::of(uiCanvas).useTextAtlas(&font, &quads);
        UiDraw d;
        d.world = &world;
        d.data = &data;
        d.a = fra;
        d.b = deu;
        d.hover = ita;
        int mx = 0, my = 0;
        screen(12.5, 42.5, mx, my);
        d.mouseX = float(mx);
        d.mouseY = float(my);
        d.showTooltip = true;
        draw_ui(uiCanvas, d, W, H);

        renderer.draw(curves, 0, {}, {}, quads, {}, front);

        Frame f;
        if (!renderer.readbackLastFrame(f.rgba, f.w, f.h))
            throw std::runtime_error("readback failed");
        const Rgb raw = f.at(5, 5);
        f.bgra = std::abs(raw.r - bg8.b) + std::abs(raw.b - bg8.r)
               < std::abs(raw.r - bg8.r) + std::abs(raw.b - bg8.b);

        int x = 0, y = 0;
        screen(2.35, 48.85, x, y);
        failures += check(f, x, y, a8, "France fill in comparison");
        screen(10.45, 51.10, x, y);
        failures += check(f, x, y, b8, "Germany fill in comparison");
        failures += check(f, int(W) - 24, 28, panel8, "panel background");

        // Text exists: count dark pixels inside the panel.
        int dark = 0;
        for (uint32_t py = 20; py < H - 20; ++py)
            for (uint32_t px = W - 410; px < W - 20; ++px) {
                const Rgb c = f.at(px, py);
                if (c.r < 90 && c.g < 90 && c.b < 90) ++dark;
            }
        if (dark < 1200) {
            std::fprintf(stderr, "m4: panel has only %d dark text pixels\n", dark);
            ++failures;
        }

        // Tooltip covers the pixel just inside its dark chip, right of the text.
        const float tipW = font.textWidth("Italy", 13.0f) + 22.0f;
        const Rgb tip = f.at(uint32_t(float(mx) + 16.0f + tipW - 6.0f),
                             uint32_t(float(my) + 18.0f + 14.0f));
        if (!(tip.r < 80 && tip.g < 80 && tip.b < 80)) {
            std::fprintf(stderr, "m4: tooltip chip at (%d,%d) = %d,%d,%d\n",
                         mx + 20, my + 30, tip.r, tip.g, tip.b);
            ++failures;
        }

        if (!write_ppm("m4_panel.ppm", f.rgba.data(), f.w, f.h, f.bgra)) {
            std::fprintf(stderr, "m4: cannot write m4_panel.ppm\n");
            ++failures;
        }

        // ── Short window: the table scrolls, header and footer stay put ───
        // At 1280×640 the compare table (549 px) does not fit above the source
        // footer, so the rows must clip and scroll. Stripes make the movement
        // observable without depending on glyph shapes.
        {
            const uint32_t SW = 1280, SH = 640;
            const PanelMetrics pm = panel_metrics(SW, SH, true);
            if (pm.maxScroll <= 0.0f) {
                std::fprintf(stderr, "m4: 640 px panel reports no overflow\n");
                ++failures;
            }
            if (panel_metrics(SW, SH, false).maxScroll <= 0.0f) {
                std::fprintf(stderr, "m4: 640 px single view reports no overflow\n");
                ++failures;
            }
            if (panel_metrics(W, H, true).maxScroll != 0.0f ||
                panel_metrics(W, H, false).maxScroll != 0.0f) {
                std::fprintf(stderr, "m4: 800 px panel should not scroll\n");
                ++failures;
            }
            if (std::fabs(clamp_panel_scroll(1e9f, SW, SH, true) - pm.maxScroll) > 1e-4f ||
                std::fabs(clamp_panel_scroll(-1e9f, SW, SH, true)) > 1e-4f) {
                std::fprintf(stderr, "m4: panel scroll clamp is wrong\n");
                ++failures;
            }

            HeadlessSurfaceProvider surface2(SW, SH);
            Renderer renderer2(surface2, assets, 3);
            renderer2.setPresentEnabled(false);
            vce::uploadTextAtlas(renderer2, font);

            Camera cam2;
            cam2.set_window(SW, SH);
            ScreenWorld p2;
            project_world(world, cam2.view(), p2);

            auto render_at = [&](float scroll) {
                std::vector<float> c2, f2, q2;
                Canvas cv(c2, SW, SH, 0, 0, 0, 0);
                TextCanvas::of(cv).useTextAtlas(&font, &q2);
                cv.clear(bg);
                draw_fills_select(cv, p2, fra, deu, land, fillA, fillB);
                cv.useFrontShapes(&f2);
                draw_borders(cv, p2, 0.7f, ink);
                cv.useFrontShapes(nullptr);

                Canvas uc(f2, SW, SH, 0, 0, 0, 0);
                uc.useFrontShapes(&f2);
                TextCanvas::of(uc).useTextAtlas(&font, &q2);
                UiDraw dd;
                dd.world = &world;
                dd.data = &data;
                dd.a = fra;
                dd.b = deu;
                dd.scroll = scroll;
                draw_ui(uc, dd, SW, SH);

                renderer2.draw(c2, 0, {}, {}, q2, {}, f2);
                Frame ff;
                if (!renderer2.readbackLastFrame(ff.rgba, ff.w, ff.h))
                    throw std::runtime_error("small-panel readback failed");
                const Rgb raw = ff.at(5, 5);
                ff.bgra = std::abs(raw.r - bg8.b) + std::abs(raw.b - bg8.r)
                        < std::abs(raw.r - bg8.r) + std::abs(raw.b - bg8.b);
                return ff;
            };

            const Color alt { 0.945f, 0.941f, 0.922f, 1.0f };
            const Rgb alt8 = to8(alt);
            const int stripeX = int(pm.panel.x) + 16;   // inside the row stripes

            Frame f0 = render_at(0.0f);
            Frame f18 = render_at(18.0f);
            Frame fEnd = render_at(1e9f);

            // The stripe and panel backgrounds differ by only 10/255, so these
            // need a tighter tolerance than the ordinary colour checks.
            failures += check_tol(f0, stripeX, 180, alt8, 3,
                                  "row 1 stripe at scroll 0");
            failures += check_tol(f0, stripeX, 160, panel8, 3,
                                  "row 0 has no stripe");
            failures += check_tol(f18, stripeX, 180, panel8, 3,
                                  "stripe moved up 18 px");
            failures += check_tol(f18, stripeX, 160, alt8, 3,
                                  "stripe now near the top");
            failures += check_tol(f0, stripeX, 584, panel8, 3,
                                  "rows clipped above the footer");
            failures += check_tol(f18, stripeX, 584, panel8, 3,
                                  "scrolled rows stay clipped");
            failures += check_tol(fEnd, stripeX, 536, alt8, 3,
                                  "last group reached at max scroll");

            // Scrollbar: dark thumb at the top, light track at the bottom.
            const int sbX = int(pm.panel.x + pm.panel.w - 8.0f) + 1;
            const Rgb thumb = f0.at(uint32_t(sbX), uint32_t(pm.rowsTop + 10.0f));
            const Rgb track = f0.at(uint32_t(sbX), uint32_t(pm.rowsBottom - 10.0f));
            if (!(thumb.r < 150 && track.r > 220)) {
                std::fprintf(stderr, "m4: scrollbar thumb %d,%d,%d track %d,%d,%d\n",
                             thumb.r, thumb.g, thumb.b, track.r, track.g, track.b);
                ++failures;
            }
            write_ppm("m4_scroll.ppm", fEnd.rgba.data(), fEnd.w, fEnd.h,
                      fEnd.bgra);
        }

        if (failures != 0) {
            std::fprintf(stderr, "m4: %d check(s) failed\n", failures);
            return 1;
        }
        std::printf("m4: ok (%d text pixels in the panel)\n", dark);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "m4: %s\n", e.what());
        return 1;
    }
}
