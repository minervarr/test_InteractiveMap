// CPU-only test of the map core: Equal Earth projection, camera, hit-testing,
// number formatting and loading of the pinned geometry. No Vulkan, no window,
// no assets beyond data/raw/ne_110m_admin_0_countries.geojson (path baked in
// by CMake), so it runs anywhere, including a build machine without a GPU.
#undef NDEBUG
#include "app.hh"
#include "format.hh"
#include "geo.hh"
#include "json.hh"
#include "world.hh"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static int failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "core_cpu_test: FAIL %s:%d  %s\n", __FILE__, \
                         __LINE__, #cond);                                   \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

static void test_projection() {
    double x = 1, y = 1;
    geo::project(0, 0, x, y);
    CHECK(near(x, 0, 1e-12) && near(y, 0, 1e-12));

    // Documented world extent: lon 180 on the equator, and the flat poles.
    geo::project(180, 0, x, y);
    CHECK(near(x, geo::kMaxX, 1e-5) && near(y, 0, 1e-12));
    geo::project(180, 90, x, y);
    CHECK(near(x, geo::kPoleX, 1e-5) && near(y, geo::kMaxY, 1e-5));
    geo::project(-180, -90, x, y);
    CHECK(near(x, -geo::kPoleX, 1e-5) && near(y, -geo::kMaxY, 1e-5));

    // Symmetry.
    double x2, y2;
    geo::project(37.5, 48.2, x, y);
    geo::project(-37.5, -48.2, x2, y2);
    CHECK(near(x, -x2, 1e-12) && near(y, -y2, 1e-12));

    // Equal area: a 1 deg x 1 deg cell at latitude 60 has the sphere's area
    // (cos(lat) * dlon * dlat) once projected, to the accuracy of a cell.
    auto cell_area = [](double lat) {
        double ax, ay, bx, by, cx, cy, dx, dy;
        geo::project(10, lat,       ax, ay);
        geo::project(11, lat,       bx, by);
        geo::project(11, lat + 1.0, cx, cy);
        geo::project(10, lat + 1.0, dx, dy);
        const double s = ax * by - bx * ay + bx * cy - cx * by
                       + cx * dy - dx * cy + dx * ay - ax * dy;
        return std::fabs(s) * 0.5;
    };
    const double rad = geo::kPi / 180.0;
    for (double lat : {0.0, 30.0, 60.0}) {
        const double want = std::cos((lat + 0.5) * rad) * rad * rad;
        CHECK(near(cell_area(lat) / want, 1.0, 5e-3));
    }
}

static void test_camera() {
    Camera cam;
    cam.set_window(1280, 800);
    const View v0 = cam.view();
    CHECK(v0.scale > 0.0f);

    // Zoom about the cursor keeps the projected point under the cursor fixed.
    const float mx = 300.0f, my = 400.0f;
    const View b = cam.view();
    const double wx = (mx - b.ox) / b.scale, wy = (b.oy - my) / b.scale;
    cam.zoom_at(4.0f, mx, my);
    const View a = cam.view();
    CHECK(cam.zoom > 3.99f);
    CHECK(near(a.sx(wx), mx, 0.05) && near(a.sy(wy), my, 0.05));

    // Zoom is clamped to 1x..40x.
    cam.zoom_at(1e6f, mx, my);
    CHECK(near(cam.zoom, 40.0, 1e-4));
    cam.zoom_at(1e-6f, mx, my);
    CHECK(near(cam.zoom, 1.0, 1e-4));

    // Panning is clamped so the map cannot leave the window; reset restores it.
    cam.zoom_at(8.0f, mx, my);
    cam.pan_by(1e6f, 1e6f);
    CHECK(std::fabs(cam.panX) < 1e5f && std::fabs(cam.panY) < 1e5f);
    cam.reset();
    CHECK(cam.zoom == 1.0f && cam.panX == 0.0f && cam.panY == 0.0f);

    // fit_view puts the world centre in the middle of the window.
    const View f = fit_view(1000, 600);
    CHECK(near(f.ox, 500, 1e-3) && near(f.oy, 300, 1e-3));
}

static void test_format() {
    CHECK(format_compact(1420000.0) == "1.42M");
    CHECK(format_compact(8.2e9) == "8.20B");
    CHECK(format_compact(340000.0) == "340k");
    CHECK(format_compact(999.0) == "999");
    CHECK(format_fixed(3.14159, 2) == "3.14");
    CHECK(format_year(0) == std::string(kMissing));
    CHECK(format_year(2023) == "2023");
}

static void test_json() {
    json::Value v;
    std::string err;
    CHECK(json::parse(R"({"a":[1,2.5,"xé"],"b":null,"c":true})", v, err));
    CHECK(v.isObject() && v.size() == 3);
    const json::Value* a = v.get("a");
    CHECK(a && a->isArray() && a->size() == 3);
    CHECK(a && a->at(1).isNumber() && near(a->at(1).number, 2.5, 1e-12));
    CHECK(a && a->at(2).isString() && a->at(2).string == "x\xc3\xa9");
    CHECK(v.get("missing") == nullptr);
    CHECK(!json::parse("{\"a\":", v, err) && !err.empty());
    CHECK(!json::parse("[1] x", v, err));
}

static const Country* find_iso(const World& w, const char* iso) {
    for (const Country& c : w.countries)
        if (c.iso3 == iso) return &c;
    return nullptr;
}

static void test_world() {
    std::ifstream in(CORE_TEST_GEOJSON, std::ios::binary);
    CHECK(bool(in));
    if (!in) return;
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();

    World world;
    std::string err;
    CHECK(world.loadGeoJSON(text, err));
    CHECK(world.countries.size() == 177);   // documented in README / PROVENANCE
    CHECK(world.ringCount == 289);

    const Country* fra = find_iso(world, "FRA");
    const Country* zaf = find_iso(world, "ZAF");
    const Country* lso = find_iso(world, "LSO");
    CHECK(fra && zaf && lso);
    if (!fra || !zaf || !lso) return;
    CHECK(fra->name == "France");
    CHECK(!world.countries.empty() && validIso3(fra->iso3));

    // South Africa carries a hole where Lesotho is.
    bool hasHole = false;
    for (const Polygon& p : zaf->polygons) hasHole |= p.rings.size() > 1;
    CHECK(hasHole);

    // Hit-testing follows the fill rule: the pixel at Lesotho's centre belongs
    // to Lesotho (drawn on top and inside South Africa's hole), a point in the
    // Karoo to South Africa, and mid-ocean to nobody.
    ScreenWorld sw;
    project_world(world, fit_view(1920, 1080), sw);
    auto at = [&](double lon, double lat) {
        double x, y;
        geo::project(lon, lat, x, y);
        const View v = fit_view(1920, 1080);
        return country_at(sw, v.sx(x), v.sy(y));
    };
    auto idx = [&](const Country* c) { return int(c - world.countries.data()); };
    CHECK(at(28.2, -29.6) == idx(lso));
    CHECK(at(22.0, -30.0) == idx(zaf));
    CHECK(at(-30.0, 0.0) == -1);

    // Projected bounding box sits inside the world extent.
    const View v = fit_view(1920, 1080);
    for (const ScreenCountry& c : sw.countries) {
        CHECK(c.minX >= v.sx(-geo::kMaxX) - 1.0f && c.maxX <= v.sx(geo::kMaxX) + 1.0f);
    }
}

int main() {
    test_projection();
    test_camera();
    test_format();
    test_json();
    test_world();
    if (failures) {
        std::fprintf(stderr, "core_cpu_test: %d failure(s)\n", failures);
        return 1;
    }
    std::puts("core_cpu_test: ok");
    return 0;
}
