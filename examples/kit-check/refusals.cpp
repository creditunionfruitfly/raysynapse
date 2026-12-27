// SPDX-License-Identifier: MIT
// A graphics card that has no memory left for one moment, on Windows (docs/graphics-failures.md). Every piece of
// memory that a frame asks for is refused once, one at a time and then all together: in the first frame, and in one
// where bodies, fires and painted pictures arrive. The frame may say what it missed or draw without it. Then a panel
// of the game fails once, after everything else has been recorded. The next frame
// has to draw, and ten frames later the picture has to be the same byte for byte as if that frame had never begun.
//   kit-check-refusals <new folder> [--debug] [--only <scene>] [--tell]
// --tell reports what every frame says and holds nothing against it.
#include <engine/device/pipeline.hpp>
#include <engine/materials/environment.hpp>
#include <engine/stage/stage.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

namespace {
using namespace engine;
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

// Stands before ID3D12Device::CreateCommittedResource, which every piece of memory of a frame comes from.
struct Card {
    using Create = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC*,
                                               D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
    static constexpr int NEVER = -1, ALL = -2;
    static inline Create real = nullptr;
    static inline bool open = false; // A frame is being drawn that may be refused something.
    static inline int refuse = NEVER, asked = 0;
    static inline std::vector<ComPtr<ID3D12Resource>> given;

    static HRESULT STDMETHODCALLTYPE create(ID3D12Device* self, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
                                            D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID id, void** out) {
        if (!open)
            return real(self, heap, flags, desc, state, clear, id, out);
        const int turn = asked++;
        if (refuse == ALL || refuse == turn)
            return E_OUTOFMEMORY;
        const auto result = real(self, heap, flags, desc, state, clear, id, out);
        ComPtr<ID3D12Resource> made;
        if (refuse == NEVER && SUCCEEDED(result) && out && SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&made))))
            given.push_back(std::move(made));
        return result;
    }
    // Every device of the process shares one table of calls, also the one that the renderer has.
    static void watch() {
        if (real)
            return;
        ComPtr<IDXGIFactory6> factory;
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<ID3D12Device> device;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))) ||
            FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            throw std::runtime_error("No device to watch");
        constexpr int place = 27; // CreateCommittedResource in ID3D12Device.
        auto* const at = &(*reinterpret_cast<void***>(device.Get()))[place];
        DWORD before = 0;
        if (!VirtualProtect(at, sizeof(void*), PAGE_READWRITE, &before))
            throw std::runtime_error("The calls of the device cannot be watched");
        real = reinterpret_cast<Create>(std::exchange(*at, reinterpret_cast<void*>(&create)));
        (void)VirtualProtect(at, sizeof(void*), before, &before);
    }
    static std::vector<std::string> names() {
        std::vector<std::string> out;
        for (const auto& one : given) {
            wchar_t text[128]{};
            UINT bytes = sizeof(text) - sizeof(wchar_t);
            (void)one->GetPrivateData(WKPDID_D3DDebugObjectNameW, &bytes, text);
            std::string name;
            for (const auto* c = text; *c; ++c)
                name += char(*c);
            out.push_back(std::move(name));
        }
        given.clear();
        return out;
    }
};

struct Scene {
    const char* name;
    bool bodies = false, pictures = false, fire = false, mirror = false, target = false, all = false;
};
constexpr Scene scenes[]{{.name = "bodies", .bodies = true}, {.name = "pictures", .pictures = true}, {.name = "fire", .fire = true},
                         {.name = "mirror", .mirror = true}, {.name = "target", .bodies = true, .pictures = true, .target = true},
                         {.name = "all", .bodies = true, .pictures = true, .fire = true, .mirror = true, .all = true}};

// A panel of the game that fails. By then the renderer has noted everything that a frame does.
struct Panel : gpu::LastPass {
    static constexpr const char* TEXT = "The panel fails";
    void draw(const Frame&) override { throw std::runtime_error(TEXT); }
};

struct Run {
    static constexpr unsigned WIDE = 480, HIGH = 270, SIDE = 256;
    static constexpr int GROWS = 7, AFTER = 10; // The slot of this frame has only ever sent small pictures.
    enum class Way { plain, given, refused, panel }; // `given`: up before the renderer began the frame.

    std::vector<std::string> said; // What each frame threw. Empty for one that drew.
    std::vector<std::string> names;
    std::vector<char> before, held, next, last; // What the window shows before that frame and after it, in the next one and in the last.
    std::string state;
    int asked = 0;

    Run(const fs::path& root, const fs::path& out, const Scene& scene, int moment, Way way, int refuse, bool debug) {
        auto light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
        stage::Stage place(stage::Budget{}, stage::Skin::gpu);
        const auto load = [&](const char* name) {
            std::ifstream file(root / "bodies" / name, std::ios::binary);
            const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
            return place.load(std::as_bytes(std::span(bytes)), name);
        };
        const auto plate = load("plate.pack");
        (void)place.spawn(plate);
        const auto star = load("star.rig");
        const auto body = [&](float side) {
            const auto one = place.spawn(star, glm::translate(glm::mat4(1), {side, 0, 0}));
            (void)place.play(one, 0, true, 0);
        };
        body(0);
        if (scene.pictures)
            place.materials(star)[0].shader = 0, place.materials(star)[0].parameters = {0, 0, 0, 0};
        if (scene.mirror)
            place.materials(plate)[0].metallic = 1, place.materials(plate)[0].roughness = .05f;
        gpu::clusters::Worth::from = gpu::clusters::Worth::hold = 0; // So few bodies too.
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .virtualGeometry = scene.all ? 32u : 0u, .occlusionCulling = scene.all, .environment = &light};
        q.temporalScale = gpu::TemporalScale::native;
        q.sunCascades = 3, q.pageSize = 512, q.sunDistance = 40;
        q.outputPass = true;
        q.volumes = scene.fire ? 2 : 0, q.volumeCells = 1u << 15;
        if (scene.pictures)
            q.shaders = {"painted"}, q.hostPictures = {{SIDE, SIDE, gpu::Picture::rgba8}, {SIDE, SIDE, gpu::Picture::r8}};
        const gpu::ReflectionPlane ground{{0, 0, 0}, {0, 1, 0}, {1, 0, 0}, {12, 12}, .5f};
        if (scene.mirror)
            q.screenReflections = true, q.reflectionPlanes = {&ground, 1};
        if (scene.all)
            q.ambientOcclusion = q.contactShadows = q.rayShadows = q.bloomPyramid = q.focusBlur = true, q.fogTile = 16, q.outlineSamples = 4;
        q.skinning = place.skinning();
        gpu::Pipeline pipeline(place.scene(), {.width = WIDE, .height = HIGH, .shaderDirectory = root / "shaders", .debug = debug, .repeatable = true}, q);
        const gpu::RenderTarget screen{WIDE, HIGH};
        if (scene.target)
            pipeline.setTargets({&screen, 1});
        const auto letters = std::make_shared<render::GlyphSheet>(render::GlyphSheet{.size = 256, .coverage = std::vector<std::uint8_t>(256 * 256)});
        Panel panel;
        Card::watch();
        std::vector<std::uint8_t> texels(std::size_t(SIDE) * SIDE * 4);
        for (int frame = 0; frame <= moment + AFTER; ++frame) {
            if (frame == GROWS && scene.bodies)
                for (const float side : {-1.4f, 1.4f, -2.6f, 2.6f})
                    body(side);
            (void)place.update(1 / 60.f);
            const bool now = frame == moment;
            std::string text;
            // With the debug layer any call can be the one that finds a mistake.
            const auto attempt = [&](auto&& step) {
                try {
                    if (text.empty())
                        step();
                } catch (const std::exception& error) {
                    text = error.what();
                }
            };
            attempt([&] { (void)place.sync(pipeline); });
            if (scene.pictures) {
                const unsigned side = frame == GROWS ? SIDE : 16;
                for (std::size_t i = 0; i < texels.size(); ++i)
                    texels[i] = std::uint8_t(i * 7 + std::size_t(frame) * 40);
                (void)pipeline.paint(0, {0, 0, side, side}, std::span(texels).first(std::size_t(side) * side * 4));
                (void)pipeline.paint(1, {0, 0, side, side}, std::span(texels).first(std::size_t(side) * side));
            }
            const gpu::VolumeSource source{.a = {0, .1f, 0}, .b = {.1f, .1f, 0}, .radius = .08f};
            const gpu::VolumeSolid bark{.a = {-.3f, .2f, 0}, .b = {.3f, .2f, 0}, .radius = .06f, .burn = 1};
            std::vector<gpu::Volume> fires(frame < GROWS ? 1 : 2);
            for (std::size_t i = 0; i < fires.size(); ++i) {
                auto& f = fires[i];
                f.id = i + 1, f.lower = {i ? .3f : -1.1f, 0, .4f}, f.upper = {i ? 1.1f : -.3f, 1.6f, 1.2f};
                f.sources = {&source, 1}, f.solids = {&bark, 1};
                f.pattern = {.texels = std::span(texels).first(64 * 64), .width = 64, .height = 64};
                f.smoke.density = 1, f.steady = true;
            }
            if (scene.fire)
                pipeline.setVolumes(fires, 1 / 60.);
            gpu::Lighting l;
            l.direction = glm::normalize(glm::vec3(.45f, .62f, .35f));
            l.radiance = {3.4f, 3.1f, 2.7f}, l.ambient = glm::vec3(0), l.clear = {.42f, .48f, .58f, 1};
            gpu::Effects e;
            e.extent = 40, e.indirect = e.bounceRadius = 0, e.samples = 1;
            e.reflections = scene.mirror ? 1.f : 0.f;
            if (scene.all) {
                e.ambientOcclusion.enabled = e.contactShadows.enabled = true;
                e.rayShadows.enabled = true;
                e.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1 / 60.f};
                e.fog.extinction = .02f;
                e.finish.bloom = .3f, e.finish.bloomFilter = gpu::BloomFilter::pyramid, e.finish.defocus = 6, e.finish.focusDistance = 2.5f;
            }
            if (scene.all && (frame == 0 || frame == GROWS)) { // One more letter of a font.
                const unsigned at = frame ? 32 : 0;
                letters->writes.push_back({at, at, 16, 16});
                for (unsigned y = 0; y < 16; ++y)
                    for (unsigned x = 0; x < 16; ++x)
                        letters->coverage[(at + y) * 256 + at + x] = std::uint8_t(x * 16);
                const render::GlyphQuad quads[]{{{0, 0, 16, 16}, {0, 0, .0625f, .0625f}}, {{20, 0, 36, 16}, {.125f, .125f, .1875f, .1875f}}};
                pipeline.setHud(gpu::Hud().glyphs(letters, quads, {8, 8}));
            }
            const glm::vec3 eye(.8f, 1.5f, 4), aim(0, .8f, 0);
            render::ViewInput view{.camera = {eye, glm::normalize(aim - eye), 1.f, float(WIDE) / HIGH, .05f, 200}, .width = WIDE, .height = HIGH,
                                   .time = float(frame) / 60, .sampling = render::Sampling::temporal};
            view.cut = frame == 0 || frame == moment + AFTER; // The last picture shows what is there and not how it came.
            // A wireframe is refused before the renderer records anything.
            place.scene().materials[0].wireframe = now && way == Way::given;
            e.lastPass = now && way == Way::panel ? &panel : nullptr;
            Card::asked = 0, Card::refuse = way == Way::refused ? refuse : Card::NEVER, Card::open = now;
            attempt([&] { scene.target ? pipeline.renderTo(0, view, l, e, place.policy()) : pipeline.draw(view, l, e, place.policy()); });
            Card::open = false;
            if (scene.target)
                attempt([&] { pipeline.present(gpu::Hud().target(0, {0, 0, WIDE, HIGH})); });
            place.scene().materials[0].wireframe = false;
            if (now)
                asked = Card::asked, names = Card::names();
            said.push_back(text);
            text.clear();
            auto* const picture = frame + 1 == moment ? &before : now && moment ? &held : frame == moment + 1 ? &next : frame == moment + AFTER ? &last : nullptr;
            if (picture && (now || said.back().empty()))
                attempt([&] {
                    const auto file = out / "picture.png";
                    pipeline.capture(file);
                    std::ifstream in(file, std::ios::binary);
                    picture->assign(std::istreambuf_iterator<char>(in), {});
                });
            if (!text.empty())
                said.back() = text;
        }
        for (const auto& why : {std::string(pipeline.volumeState().reason), pipeline.virtualGeometry().reason, pipeline.occlusionCulling().reason,
                                std::string(pipeline.rayShadows().drawn ? "" : pipeline.rayShadows().reason)})
            if (why.contains("memory"))
                state += (state.empty() ? "" : ", ") + why;
        adapter = pipeline.adapter();
    }
    std::string adapter;
};
} // namespace

// TRIAL
void resizing(const fs::path& root, bool debug) {
    for (int i = 0, most = 1; i < most; ++i) {
        stage::Stage place(stage::Budget{}, stage::Skin::gpu);
        std::ifstream file(root / "bodies/plate.pack", std::ios::binary);
        const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
        const auto plate = place.load(std::as_bytes(std::span(bytes)), "plate");
        (void)place.spawn(plate);
        place.materials(plate)[0].metallic = 1, place.materials(plate)[0].roughness = .05f;
        auto light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false, .environment = &light};
        const gpu::ReflectionPlane ground{{0, 0, 0}, {0, 1, 0}, {1, 0, 0}, {12, 12}, .5f};
        q.screenReflections = true, q.reflectionPlanes = {&ground, 1}, q.temporalScale = gpu::TemporalScale::native;
        gpu::Pipeline pipeline(place.scene(), {.width = 480, .height = 270, .shaderDirectory = root / "shaders", .debug = debug, .repeatable = true}, q);
        Card::watch();
        glm::uvec2 size(480, 270);
        const auto draw = [&]() -> std::string {
            (void)place.sync(pipeline);
            gpu::Lighting l;
            gpu::Effects e;
            e.indirect = e.bounceRadius = 0, e.samples = 1, e.reflections = 1;
            const glm::vec3 eye(.8f, 1.5f, 4), aim(0, .8f, 0);
            render::ViewInput view{.camera = {eye, glm::normalize(aim - eye), 1.f, float(size.x) / float(size.y), .05f, 200}, .width = size.x, .height = size.y,
                                   .sampling = render::Sampling::temporal};
            try {
                pipeline.draw(view, l, e, place.policy());
                return pipeline.reflectionState().technique == gpu::ReflectionTechnique::planar ? "planar" : "another reflection";
            } catch (const std::exception& error) {
                return error.what();
            }
        };
        std::cout << "resize " << i << ": before " << draw() << ", " << draw();
        Card::asked = 0, Card::refuse = i, Card::open = true;
        std::string text = "goes";
        try {
            pipeline.resize(640, 360);
            size = {640, 360};
        } catch (const std::exception& error) {
            text = error.what();
        }
        Card::open = false;
        most = (std::max)(most, text == "goes" ? 0 : i + 2);
        std::cout << " | resize " << text << std::flush << " | then " << draw() << std::flush << ", " << draw() << std::flush;
        try {
            pipeline.resize(640, 360);
            size = {640, 360};
            text = "goes";
        } catch (const std::exception& error) {
            text = error.what();
        }
        std::cout << " | again " << text << " | then " << draw() << ", " << draw() << std::endl;
    }
}

int main(int argc, char** argv) try {
    std::vector<std::string_view> args(argv + 1, argv + argc);
    if (args.size() == 2 && args[0] == "--resize") // TRIAL
        return resizing(fs::absolute(argv[0]).parent_path(), args[1] == "debug"), 0;
    const bool debug = std::erase(args, "--debug") > 0, tell = std::erase(args, "--tell") > 0;
    std::string_view only;
    if (const auto at = std::ranges::find(args, "--only"); at != args.end() && at + 1 != args.end())
        only = *(at + 1), args.erase(at, at + 2);
    if (args.size() != 1 || args[0].starts_with("--"))
        throw std::runtime_error("Usage: kit-check-refusals <new folder> [--debug] [--only <scene>] [--tell]");
    const fs::path out(args[0]), root = fs::absolute(argv[0]).parent_path();
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh folder");
    int bad = 0, runs = 0;
    std::string adapter;
    for (const auto& scene : scenes) {
        if (!only.empty() && only != scene.name)
            continue;
        for (const int moment : {0, Run::GROWS}) {
            const std::string where = std::string(scene.name) + (moment ? " while it grows" : " at the start");
            const Run plain(root, out, scene, moment, Run::Way::plain, Card::NEVER, debug);
            const Run given(root, out, scene, moment, Run::Way::given, Card::NEVER, debug);
            adapter = plain.adapter;
            if (plain.said != std::vector<std::string>(plain.said.size()) || given.said[std::size_t(moment)].empty())
                throw std::runtime_error(where + ": the frames without a refusal are not as they should be");
            std::cout << where << ": asks for " << plain.asked << " pieces\n";
            for (int i = 0; i <= plain.asked + !scene.target; ++i) { // A view in a target has no panel.
                const bool all = i == plain.asked, panel = i > plain.asked;
                const Run run(root, out, scene, moment, panel ? Run::Way::panel : Run::Way::refused, panel ? Card::NEVER : all ? Card::ALL : i, debug);
                ++runs;
                const auto& now = run.said[std::size_t(moment)];
                const auto& control = now.empty() ? plain : given;
                const auto& end = scene.fire ? control : plain; // The gas starts again after a frame that did not draw.
                const std::string what = panel ? Panel::TEXT : all ? "everything" : plain.names[std::size_t(i)];
                std::vector<std::string> wrong;
                const auto lost = std::count_if(run.said.begin() + moment + 1, run.said.end(), [](const auto& s) { return !s.empty(); });
                if (lost)
                    wrong.push_back(std::to_string(lost) + " of the next ten frames do not draw, first: " + *std::find_if(run.said.begin() + moment + 1, run.said.end(), [](const auto& s) { return !s.empty(); }));
                if (!now.empty() && !all && !now.contains(what))
                    wrong.push_back("does not name what it missed");
                if (!now.empty() && run.held != run.before)
                    wrong.push_back("the window does not keep the last picture");
                if (!lost && run.state.empty() && run.last != end.last)
                    wrong.push_back("still another picture after ten frames");
                else if (!lost && run.state.empty() && !scene.all && run.next != control.next) // There trees and clusters come a frame apart.
                    wrong.push_back("another picture in the next frame");
                std::cout << "  " << what << ": " << (now.empty() ? run.state.empty() ? "draws" : "draws, " + run.state : now);
                for (const auto& each : wrong)
                    std::cout << " | " << each;
                std::cout << std::endl;
                bad += !wrong.empty();
            }
        }
    }
    std::cout << "refusals " << runs << " runs, " << bad << " wrong, " << adapter << '\n';
    return bad && !tell;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
