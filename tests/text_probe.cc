// Text probe for the MSDF path with the Inter face. Draws the same string at
// 11, 16, 24 and 48 px so an atlas/layout problem is separable from ordinary
// minification. Headless; writes text_probe.ppm.

#include "asset_reader.hh"
#include "canvas.hh"
#include "text_atlas.hh"
#include "font_assets.hh"
#include "text_canvas.hh"
#include "headless.hh"
#include "raster_font.hh"
#include "renderer.hh"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef TEXT_PROBE_ASSET_ROOT
#define TEXT_PROBE_ASSET_ROOT ""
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

}  // namespace

int main() {
    if (!headless_surface_supported()) return 77;
    RootReader assets;
    assets.root = TEXT_PROBE_ASSET_ROOT;

    try {
        HeadlessSurfaceProvider surface(720, 420);
        Renderer renderer(surface, assets, 3);
        renderer.setPresentEnabled(false);

        RasterFont font;
        VfeAssets fontAssets(assets);
        if (!font.open(fontAssets, "fonts/InterVariable.ttf")) {
            std::fprintf(stderr, "text_probe: font failed\n");
            return 1;
        }
        std::vector<uint32_t> cps;
        for (uint32_t cp = 0x20; cp <= 0xFF; ++cp) cps.push_back(cp);
        (void)font.ensureGlyphs(cps, { 11, 16, 24, 36, 48 });
        vce::uploadTextAtlas(renderer, font);
        if (!vce::textAtlasReady(renderer)) {
            std::fprintf(stderr, "text_probe: text pipeline not ready\n");
            return 1;
        }

        std::vector<float> curves, front, quads;
        Canvas canvas(curves, renderer.width(), renderer.height(),
                      0, 0, 0, 0);
        TextCanvas::of(canvas).useTextAtlas(&font, &quads);
        canvas.clear(Color{1.0f, 1.0f, 1.0f, 1.0f});
        const Color ink{0.1f, 0.1f, 0.1f, 1.0f};

        const char* s = "Population 68.7M  Port-Gentil";
        TextCanvas::of(canvas).text(s, 24, 50, 11, ink);
        TextCanvas::of(canvas).text(s, 24, 110, 16, ink);
        TextCanvas::of(canvas).text(s, 24, 190, 24, ink);
        TextCanvas::of(canvas).text(s, 24, 300, 48, ink);

        renderer.draw(curves, 0, {}, {}, quads, {}, front);

        std::vector<uint8_t> rgba;
        uint32_t w = 0, h = 0;
        if (!renderer.readbackLastFrame(rgba, w, h)) {
            std::fprintf(stderr, "text_probe: readback failed\n");
            return 1;
        }
        FILE* f = std::fopen("text_probe.ppm", "wb");
        std::fprintf(f, "P6\n%u %u\n255\n", w, h);
        for (uint32_t i = 0; i < w * h; ++i) {
            const uint8_t* p = rgba.data() + size_t(i) * 4;
            std::fputc(p[0], f); std::fputc(p[1], f); std::fputc(p[2], f);
        }
        std::fclose(f);
        std::printf("text_probe: atlas %ux%u\n", font.atlasW(), font.atlasH());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "text_probe: %s\n", e.what());
        return 1;
    }
}
