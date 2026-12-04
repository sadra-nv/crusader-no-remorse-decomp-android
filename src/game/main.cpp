// crusader: runs the game from a saved game (milestone 1: the world runs, the
// camera moves with the arrow keys).
//
//   crusader [data | game.iso | GAME.GOG] [--mod DIR] [--save N | --new-game | --map N [--egg E]] [-laurie] [--fullscreen] [--auto-save-names]  (neither: the start-up movies, then the menu) [--movie NAME | --movie-overlay NAME] [--frames N [--scroll DX DY] [--walk] [--fire] [--laser | --laser-green [--turn N]] [--load FILE] [--use ID] [--hit ID] [--menu | --menu-load | --menu-credits | --menu-options | --menu-gamepad | --menu-display | --menu-new | --menu-no-limit] --png out.png [--wav out.wav] [--save-to FILE]]

#include "core/iso_image.hpp"
#include "core/language.hpp"
#include "core/no_regret.hpp"
#include "core/news.hpp"
#include "core/png_writer.hpp"
#include "platform/gl_lighting.hpp"
#include "core/self_update.hpp"
#include "platform/http_get.hpp"
#include "platform/process.hpp"
#include "crusader_version.hpp"
#include "engine/ui/christmas_hat.hpp"
#include "engine/ui/enhancements_screen.hpp"
#include "engine/world/ceiling_lights.hpp"
#include "engine/world/inventory.hpp"
#include "engine/world/projectile.hpp"
#include "game/game.hpp"
#include "platform/key_remap.hpp"
#include "platform/real_shift.hpp"
#include "platform/sdl_audio.hpp"
#include "platform/sdl_gamepad.hpp"
#include "platform/sdl_input.hpp"
#include "platform/sdl_presenter.hpp"

#ifndef __ANDROID__
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>

#ifdef __ANDROID__
#include <SDL_system.h>
#include <jni.h>
#include <mutex>
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <filesystem>
#include <string>
#include <vector>

using namespace crusader;

namespace {

constexpr std::uint32_t kFrameUs = 1'000'000 / 60;

// @orig none: the port's window title (taskbar, title bar)
constexpr const char* kWindowTitle = "Crusader: No Remorse — DECOMP";

// @orig none: start-up diagnostics of the port
std::string diagnostics(Game& game, const RenderStats& stats, double fps) {
    std::size_t unbound = 0;
    for (const auto& [n, calls] : game.machine().unbound_intrinsic_calls()) unbound += calls;
    const GameState& s = game.world().state;
    char text[256];
    std::snprintf(text, sizeof text,
                  "crusader  camera (%d, %d, %d)  %.0f fps  processes %zu  items %zu drawn %zu  "
                  "usecode faults %zu  missing intrinsic calls %zu",
                  s.camera_x, s.camera_y, s.camera_z, fps, game.kernel().process_count(), game.world().item_count(),
                  stats.drawn, game.machine().faults().size(), unbound);
    return text;
}

// Mono 16-bit PCM WAV.
// @orig none: WAV export for the tools
void write_wav(const std::string& path, const std::vector<std::int16_t>& samples, int rate) {
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    const auto bytes = static_cast<std::uint32_t>(samples.size() * 2);
    out.write("RIFF", 4);
    u32(36 + bytes);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(1);
    u32(static_cast<std::uint32_t>(rate));
    u32(static_cast<std::uint32_t>(rate * 2));
    u16(2);
    u16(16);
    out.write("data", 4);
    u32(bytes);
    out.write(reinterpret_cast<const char*>(samples.data()), bytes);
}

// --check-online: what the main menu would show, from the network.
// @orig none: port's online news
int check_online() {
    const auto release_json = http_get(kLatestReleaseUrl);
    const auto news_json = http_get(kNewsUrl);
    const auto current = parse_semver(CRUSADER_VERSION);
    std::printf("this version: %s\n", CRUSADER_VERSION);
    if (!release_json) std::printf("latest release: could not be fetched\n");
    else if (const auto latest = parse_latest_release(*release_json)) {
        std::printf("latest release: %s (%s)%s\n", latest->version.text().c_str(), latest->url.c_str(),
                    current && latest->version > *current ? " - newer, the menu tells it" : "");
    } else {
        std::printf("latest release: unreadable answer\n");
    }
    if (!news_json) {
        std::printf("news: could not be fetched\n");
        return 1;
    }
    for (const char* language : {"en", "fr", "de"}) {
        const auto news = select_news(*news_json, static_cast<std::int64_t>(std::time(nullptr)), current, language);
        std::printf("news (%s): %zu\n", language, news.size());
        for (const NewsItem& n : news) std::printf("  %s  %s\n", format_day(n.date).c_str(), n.title.c_str());
    }
    return release_json ? 0 : 1;
}

// The network as the self-update uses it, or the files of `from` when it is
// given (--online-from): the asset a URL names is the file of that name.
// @orig none: port's self-update
UpdateHooks update_hooks(const std::filesystem::path& from) {
    UpdateHooks hooks;
    if (from.empty()) {
        hooks.fetch = [](const std::string& url) { return http_get(url); };
        hooks.download = [](const std::string& url, const std::filesystem::path& file, std::uint64_t size,
                            const std::function<bool(std::uint64_t)>& progress) {
            return http_download(url, file, size, progress);
        };
        return hooks;
    }
    hooks.fetch = [from](const std::string& url) -> std::optional<std::string> {
        std::ifstream in(from / std::filesystem::path(url.substr(url.rfind('/') + 1)), std::ios::binary);
        if (!in) return std::nullopt;
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    hooks.download = [from](const std::string& url, const std::filesystem::path& file, std::uint64_t,
                            const std::function<bool(std::uint64_t)>& progress) {
        std::ifstream in(from / std::filesystem::path(url.substr(url.rfind('/') + 1)), std::ios::binary);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (!in || !out) return false;
        std::vector<char> buffer(1 << 16);
        std::uint64_t written = 0;
        while (in) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            out.write(buffer.data(), in.gcount());
            written += static_cast<std::uint64_t>(in.gcount());
            if (!progress(written)) return false;
        }
        return static_cast<bool>(out);
    };
    return hooks;
}

// --install-update DIR: the latest release, installed into DIR.
// @orig none: port's self-update
int install_update(const std::filesystem::path& dir, const std::string& exe_name) {
    const auto release_json = http_get(kLatestReleaseUrl);
    const auto release = release_json ? parse_latest_release(*release_json) : std::nullopt;
    if (!release) {
        std::fprintf(stderr, "cannot read the latest release\n");
        return 1;
    }
    const char* suffix = platform_archive_suffix();
    SelfUpdater updater(update_hooks({}), dir, exe_name, suffix ? suffix : "");
    if (!updater.can_install(*release)) {
        std::fprintf(stderr, "release %s has no package for this system\n", release->version.text().c_str());
        return 1;
    }
    std::printf("installing %s into %s (replacing %s)\n", release->version.text().c_str(), dir.string().c_str(),
                exe_name.c_str());
    updater.start(*release);
    for (UpdatePhase last = UpdatePhase::kIdle;;) {
        const UpdateStatus status = updater.status();
        if (status.phase != last || status.phase == UpdatePhase::kDownloading) {
            std::printf("\rphase %d: %llu / %llu bytes   ", static_cast<int>(status.phase),
                        static_cast<unsigned long long>(status.done), static_cast<unsigned long long>(status.total));
            std::fflush(stdout);
            last = status.phase;
        }
        if (status.phase == UpdatePhase::kDone) {
            std::printf("\ndone: the old files are kept as .old, listed in .update-backup.txt\n");
            return 0;
        }
        if (status.phase == UpdatePhase::kFailed) {
            std::printf("\nfailed (%d): %s\n", static_cast<int>(status.failure), status.detail.c_str());
            return 1;
        }
        SDL_Delay(50);
    }
}

// The browser, on a page (the release of the update notice).
// @orig none: port's online news
void open_url(const std::string& url) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
    if (SDL_OpenURL(url.c_str()) != 0) std::fprintf(stderr, "cannot open %s: %s\n", url.c_str(), SDL_GetError());
#else
    std::fprintf(stderr, "cannot open %s: SDL too old\n", url.c_str());
#endif
}

// The performance overlay (F11, or --perf at start; No Remorse issue #35):
// where a frame's time goes, averaged over half a second, in the top left
// corner of the screen. Drawn over the world, so never lit.
class PerfOverlay {
public:
    struct Frame {
        double total = 0, update = 0, draw = 0, light = 0, present = 0;
    };

    // @orig none: port's performance overlay
    void add(const Frame& f, const WorldLighting* lighting) {
        sum_.total += f.total, sum_.update += f.update, sum_.draw += f.draw, sum_.light += f.light;
        sum_.present += f.present;
        worst_ = std::max(worst_, f.total);
        if (lighting && lighting->captured()) {
            const LightingTimes& t = lighting->times();
            light_.capture += t.capture, light_.gather += t.gather, light_.prepare += t.prepare, light_.cpu += t.cpu;
            light_.gpu.upload += t.gpu.upload, light_.gpu.draw += t.gpu.draw, light_.gpu.readback += t.gpu.readback;
            light_.used_gpu = t.used_gpu;
            light_.lights = t.lights, light_.boxes = t.boxes, light_.puffs = t.puffs;
            light_.max_tile_lights = t.max_tile_lights;
            ++lit_frames_;
        }
        ++frames_;
        if (sum_.total < 500) return;
        const double n = double(frames_), m = double(std::max(lit_frames_, 1));
        lines_.clear();
        char text[160];
        std::snprintf(text, sizeof text, "%.0f FPS  FRAME %.1f MS  WORST %.1f", 1000.0 * n / sum_.total,
                      sum_.total / n, worst_);
        lines_.push_back(text);
        std::snprintf(text, sizeof text, "GAME %.1f  DRAW %.1f  LIGHT %.1f  SHOW %.1f", sum_.update / n, sum_.draw / n,
                      sum_.light / n, sum_.present / n);
        lines_.push_back(text);
        if (lit_frames_ > 0) {
            std::snprintf(text, sizeof text, "CAPTURE %.1f  GATHER %.1f  %s %.1f", light_.capture / m,
                          light_.gather / m, light_.used_gpu ? "PREPARE" : "PROCESSOR",
                          (light_.used_gpu ? light_.prepare : light_.cpu) / m);
            lines_.push_back(text);
            if (light_.used_gpu) {
                std::snprintf(text, sizeof text, "GPU: SEND %.1f  SHADE %.1f  READ %.1f", light_.gpu.upload / m,
                              light_.gpu.draw / m, light_.gpu.readback / m);
                lines_.push_back(text);
            }
            std::snprintf(text, sizeof text, "LIGHTS %zu  BOXES %zu  PUFFS %zu  TILE %d", light_.lights,
                          light_.boxes, light_.puffs, light_.max_tile_lights);
            lines_.push_back(text);
        }
        sum_ = {};
        light_ = {};
        worst_ = 0;
        frames_ = lit_frames_ = 0;
    }

    // `extra`: lines under the figures (quality, view size, GPU).
    // @orig none: port's performance overlay
    void draw(Surface8& screen, const FontSet& fonts, const Palette& palette, const std::vector<std::string>& extra) const {
        int bright = 15, dark = 0;
        const auto lum = [&](int i) {
            const Rgb& c = palette.colors[i];
            return c.r * 3 + c.g * 6 + c.b;
        };
        for (int i = 15; i < 256; ++i) {
            if (lum(i) > lum(bright)) bright = i;
            if (lum(i) < lum(dark)) dark = i;
        }
        std::vector<std::string> all = lines_;
        all.insert(all.end(), extra.begin(), extra.end());
        if (all.empty()) return;
        constexpr int kFont = 6, kLine = 12, kX = 6, kY = 6;
        int width = 0;
        for (const std::string& line : all) width = std::max(width, TextWriter(fonts, kFont).measure(line).width);
        fill_rect(screen, kX - 4, kY - 3, std::min(kX + width + 4, screen.width - 1),
                  std::min(kY + kLine * static_cast<int>(all.size()) + 2, screen.height - 1),
                  static_cast<std::uint8_t>(dark));
        int y = kY + TextWriter(fonts, kFont).baseline();
        for (const std::string& line : all) {
            print_tinted(screen, fonts, kFont, kX, y, line, bright);
            y += kLine;
        }
    }

private:
    Frame sum_;
    LightingTimes light_;
    double worst_ = 0;
    int frames_ = 0, lit_frames_ = 0;
    std::vector<std::string> lines_;
};

// The overlay's lines under the figures: the lighting's quality, the view's
// size, the GPU.
// @orig none: port's performance overlay
std::vector<std::string> perf_details(const Game& game, const Surface8& screen, const GlLighting* gpu) {
    std::vector<std::string> lines;
    char text[200];
    static const char* const kQualities[] = {"LOW", "MEDIUM", "HIGH"};
    if (game.config().lighting) {
        std::snprintf(text, sizeof text, "VIEW %dX%d  LIGHTING %s", screen.width, screen.height,
                      kQualities[std::clamp(game.config().lighting_quality, 0, 2)]);
    } else {
        std::snprintf(text, sizeof text, "VIEW %dX%d  LIGHTING OFF", screen.width, screen.height);
    }
    lines.push_back(text);
    if (gpu && game.config().lighting) {
        std::string name = gpu->description();
        for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        lines.push_back(name.substr(0, 60));
    }
    return lines;
}

void print_faults(Game& game) {
    for (const auto& f : game.machine().faults()) {
        std::fprintf(stderr, "usecode fault: %s (class 0x%04X ip 0x%04X)\n", f.message.c_str(), f.class_id, f.ip);
    }
}

}  // namespace

#ifdef __ANDROID__
namespace {

struct VirtualPadEvent {
    bool is_axis;
    int code;
    int value;
};

std::mutex g_virtual_pad_mutex;
std::vector<VirtualPadEvent> g_virtual_pad_queue;

}  // namespace

extern "C" JNIEXPORT void JNICALL
Java_org_crusader_noremorse_CrusaderActivity_nativePadButton(JNIEnv*, jclass, jint button, jboolean pressed) {
    const std::lock_guard<std::mutex> lock(g_virtual_pad_mutex);
    g_virtual_pad_queue.push_back({false, static_cast<int>(button), pressed ? 1 : 0});
}

extern "C" JNIEXPORT void JNICALL
Java_org_crusader_noremorse_CrusaderActivity_nativePadAxis(JNIEnv*, jclass, jint axis, jint value) {
    const std::lock_guard<std::mutex> lock(g_virtual_pad_mutex);
    g_virtual_pad_queue.push_back({true, static_cast<int>(axis), static_cast<int>(value)});
}
#ifdef __ANDROID__
void notify_android_ui_state(bool in_play, bool physical_pad) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    if (cls) {
        jmethodID mid = env->GetMethodID(cls, "onGameUiStateChanged", "(ZZ)V");
        if (mid) {
            env->CallVoidMethod(activity, mid, in_play ? JNI_TRUE : JNI_FALSE,
                                physical_pad ? JNI_TRUE : JNI_FALSE);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
    }
    env->DeleteLocalRef(activity);
}
#endif

#endif

// @orig none: command line and SDL start-up of the port
int main(int argc, char** argv) {
#ifndef __ANDROID__
    SDL_SetMainReady();
#endif
    // The file this program runs from, before anything renames it (an update).
    const std::filesystem::path exe = current_executable();
    std::string port_version = CRUSADER_VERSION;  // --port-version
    std::filesystem::path install_update_dir;     // --install-update
    bool restart = false;                         // an update was installed: start again
    std::filesystem::path data = "data", iso, mod;
    int start_map = 0, start_egg = 0x1E;
    int save = 1, frames = 0;
    bool new_game = false, save_given = false, fullscreen = false, debug_title = false, auto_save_names = false;
    int png_width = Game::kScreenWidth, png_height = Game::kScreenHeight;
    bool classic = false;
    bool lighting = false;
    bool cpu_lighting = false;
    bool perf = false;
    bool original_view = false;
    bool laurie = false;
    double gamma = 1.0;
    std::int32_t scroll_x = 0, scroll_y = 0;
    bool laser = false, laser_green = false;
    int turn = 0;
    std::string load_file;
    bool walk = false, fire = false, menu = false, menu_load = false, menu_credits = false, menu_options = false, menu_gamepad = false, menu_display = false,
         menu_new = false, menu_no_limit = false, menu_news = false;
    bool offline = false, online_ask = false;
    std::filesystem::path online_from;
    std::string png, wav, movie;
    std::filesystem::path save_to;
    int use = 0;
    int hit = 0;
    MovieKind movie_kind = MovieKind::kCutscene;

#ifdef __ANDROID__
    fullscreen = true;
    auto_save_names = true;
    offline = true;
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("crusader-no-remorse %s\n", CRUSADER_VERSION);
            return 0;
        }
        if (std::strcmp(argv[i], "--save") == 0 && i + 1 < argc) save = std::stoi(argv[++i]), save_given = true;
        else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) frames = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--png") == 0 && i + 1 < argc) png = argv[++i];
        else if (std::strcmp(argv[i], "--wav") == 0 && i + 1 < argc) wav = argv[++i];
        else if (std::strcmp(argv[i], "--save-to") == 0 && i + 1 < argc) save_to = argv[++i];
        else if (std::strcmp(argv[i], "--new-game") == 0) new_game = true;
        else if (std::strcmp(argv[i], "--mod") == 0 && i + 1 < argc) mod = argv[++i];
        else if (std::strcmp(argv[i], "--map") == 0 && i + 1 < argc) start_map = std::stoi(argv[++i], nullptr, 0), new_game = true;
        else if (std::strcmp(argv[i], "--egg") == 0 && i + 1 < argc) start_egg = std::stoi(argv[++i], nullptr, 0);
        else if (std::strcmp(argv[i], "--fullscreen") == 0) fullscreen = true;
        else if (std::strcmp(argv[i], "--auto-save-names") == 0) auto_save_names = true;
        else if (std::strcmp(argv[i], "--debug-title") == 0) debug_title = true;
        else if (std::strcmp(argv[i], "--classic") == 0) classic = true;
        else if (std::strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            std::sscanf(argv[++i], "%dx%d", &png_width, &png_height);
        }
        else if (std::strcmp(argv[i], "--gamma") == 0 && i + 1 < argc) gamma = std::stod(argv[++i]);
        else if (std::strcmp(argv[i], "--movie") == 0 && i + 1 < argc) movie = argv[++i];
        else if (std::strcmp(argv[i], "--movie-overlay") == 0 && i + 1 < argc) {
            movie = argv[++i];
            movie_kind = MovieKind::kOverlay;
        }
        else if (std::strcmp(argv[i], "--walk") == 0) walk = true;
        else if (std::strcmp(argv[i], "--fire") == 0) fire = true;
        else if (std::strcmp(argv[i], "--laser") == 0) laser = true;
        else if (std::strcmp(argv[i], "--laser-green") == 0) laser = laser_green = true;
        else if (std::strcmp(argv[i], "--turn") == 0 && i + 1 < argc) turn = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--load") == 0 && i + 1 < argc) load_file = argv[++i], save_given = true;
        else if (std::strcmp(argv[i], "--lighting") == 0) lighting = true;
        else if (std::strcmp(argv[i], "--cpu-lighting") == 0) cpu_lighting = true;
        else if (std::strcmp(argv[i], "--perf") == 0) perf = true;
        else if (std::strcmp(argv[i], "--original") == 0) original_view = true;
        else if (std::strcmp(argv[i], "--use") == 0 && i + 1 < argc) use = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--hit") == 0 && i + 1 < argc) hit = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--menu") == 0) menu = true;
        else if (std::strcmp(argv[i], "--menu-load") == 0) menu = menu_load = true;
        else if (std::strcmp(argv[i], "--menu-credits") == 0) menu = menu_credits = true;
        else if (std::strcmp(argv[i], "--menu-options") == 0) menu = menu_options = true;
        else if (std::strcmp(argv[i], "--menu-gamepad") == 0) menu = menu_options = menu_gamepad = true;
        else if (std::strcmp(argv[i], "--menu-display") == 0) menu = menu_options = menu_display = true;
        else if (std::strcmp(argv[i], "--menu-new") == 0) menu = menu_new = true;
        else if (std::strcmp(argv[i], "--menu-no-limit") == 0) menu = menu_no_limit = true;
        else if (std::strcmp(argv[i], "--menu-news") == 0) menu = menu_news = true;
        else if (std::strcmp(argv[i], "--offline") == 0) offline = true;
        else if (std::strcmp(argv[i], "--check-online") == 0) return check_online();
        else if (std::strcmp(argv[i], "--online-from") == 0 && i + 1 < argc) online_from = argv[++i];
        else if (std::strcmp(argv[i], "--port-version") == 0 && i + 1 < argc) port_version = argv[++i];
        else if (std::strcmp(argv[i], "--install-update") == 0 && i + 1 < argc) install_update_dir = argv[++i];
        else if (std::strcmp(argv[i], "--online-ask") == 0) online_ask = true;
        else if (std::strcmp(argv[i], "--scroll") == 0 && i + 2 < argc) {
            scroll_x = std::stoi(argv[++i]);
            scroll_y = std::stoi(argv[++i]);
        }
        else if (std::strncmp(argv[i], "-laurie", 7) == 0) laurie = true;
        else if (std::filesystem::path p = argv[i]; is_disc_image(p)) iso = p;
        else data = argv[i];
    }

#ifdef __ANDROID__
    {
        std::filesystem::path base_dir = data.is_absolute() ? data.parent_path() : std::filesystem::path();
        if (base_dir.empty()) {
            if (const char* ext = SDL_AndroidGetExternalStoragePath()) base_dir = ext;
            else if (const char* internal = SDL_AndroidGetInternalStoragePath()) base_dir = internal;
        }
        if (!base_dir.empty()) {
            chdir(base_dir.c_str());
            if (!data.is_absolute()) data = base_dir / data;
        }
    }
#endif

    if (!install_update_dir.empty()) {
        SDL_Init(SDL_INIT_TIMER);
        return install_update(install_update_dir, exe.filename().string());
    }

    try {
        prepare_game_data(data, iso);
        if (!std::filesystem::exists(data / "STATIC")) {
            throw std::runtime_error("no game data in '" + data.string() +
                                     "': copy the files of an install of the game (French 1.08, US 1.23 or English 1.01) there, or its .iso image (GAME.GOG in the GOG release)");
        }
        {
            std::filesystem::path languages = "languages";
            if (char* base = SDL_GetBasePath()) {
                const std::filesystem::path beside = std::filesystem::path(base) / "languages";
                SDL_free(base);
                if (std::error_code error; std::filesystem::is_directory(beside, error)) languages = beside;
            }
            set_languages_dir(languages);
        }
        {
            std::vector<std::filesystem::path> dirs;
            std::filesystem::path beside;
            if (char* base = SDL_GetBasePath()) {
                beside = base;
                SDL_free(base);
            }
            if (!beside.empty()) dirs.push_back(beside / "noregret");
            dirs.push_back("noregret");
            if (!beside.empty()) dirs.push_back(beside / "isos");
            dirs.push_back("isos");
            set_no_regret_dirs(std::move(dirs));
        }
        {
            std::vector<std::filesystem::path> dirs;
            if (!mod.empty()) dirs.push_back(mod / "ceiling_lights");
            if (char* base = SDL_GetBasePath()) {
                dirs.push_back(std::filesystem::path(base) / "ceiling_lights");
                SDL_free(base);
            }
            dirs.push_back("ceiling_lights");
            set_ceiling_lights_dirs(std::move(dirs));
        }
        struct SdlQuitLast {
            ~SdlQuitLast() { SDL_Quit(); }
        } sdl_quit_last;
        Game game(data, {}, mod);
        game.set_port_version(port_version);
        if (!online_from.empty()) {
            game.config().check_updates = online_ask ? -1 : 1;
            game.enable_online(
                [online_from](const std::string& url) -> std::optional<std::string> {
                    std::ifstream in(online_from / (url == kLatestReleaseUrl ? "release.json" : "news.json"),
                                     std::ios::binary);
                    if (!in) return std::nullopt;
                    return std::string(std::istreambuf_iterator<char>(in), {});
                },
                open_url, true);
        } else if (!offline && png.empty()) {
            game.enable_online([](const std::string& url) { return http_get(url); }, open_url);
        }
#ifndef __ANDROID__
        if (!exe.empty() && !offline && png.empty()) {
            clean_after_update(exe.parent_path());
            game.enable_self_update(update_hooks(online_from), exe.parent_path(), exe.filename().string(),
                                    platform_archive_suffix());
        } else if (!exe.empty() && !online_from.empty()) {
            game.enable_self_update(update_hooks(online_from), exe.parent_path(), exe.filename().string(),
                                    platform_archive_suffix(), true);
        }
#endif

        if (lighting) game.config().lighting = true;
        std::unique_ptr<GlLighting> lighting_gpu;
        bool lighting_gpu_tried = cpu_lighting;
        auto start_lighting_gpu = [&] {
            if (lighting_gpu_tried || !game.config().lighting) return;
            lighting_gpu_tried = true;
            std::string why;
            lighting_gpu = GlLighting::create(&why);
            if (lighting_gpu) game.set_lighting_gpu(lighting_gpu.get());
            else std::fprintf(stderr, "3D lighting on the processor: %s\n", why.c_str());
        };
        start_lighting_gpu();
        game.set_auto_save_names(auto_save_names);
        {
            const std::time_t now = std::time(nullptr);
            std::tm date{};
#ifdef _WIN32
            const bool known = localtime_s(&date, &now) == 0;
#else
            const bool known = localtime_r(&now, &date) != nullptr;
#endif
            game.set_christmas(known && is_christmas(date));
        }
        if (start_map > 0) game.set_start(start_map, static_cast<std::uint16_t>(start_egg));
        if (laurie) game.enable_cheats();
        const bool start_up = !new_game && !save_given && png.empty() && movie.empty();
        if (new_game) game.new_game(0);
        else if (start_up) game.start_up();
        else if (!load_file.empty()) game.load_save_file(load_file);
        else game.load_save(save);
        if (laser) game.config().laser_sight = true;
        if (laser_green) game.config().laser_colour = 1;
        if (original_view) game.toggle_original_view();
        if (!movie.empty()) game.play_movie(movie, movie_kind);
        Surface8 screen(png_width, png_height);
        RenderStats stats;

        if (!png.empty()) {
            if (walk) game.key(0x48, true, true, 0);
            game.capture_sound(!wav.empty());
            if (use) use_item(game.world(), static_cast<ObjId>(use));
            if (hit) apply_damage(game.kernel(), game.world(), game.animations(), static_cast<ObjId>(hit), 1, 0, 200, 2);
            for (int i = 0; i < frames; ++i) {
                if (scroll_x || scroll_y) game.move_camera(scroll_x, scroll_y);
                if (fire && i % 40 == 0) {
                    game.key(0x39, false, true, 0, ' ');
                    game.key(0x39, false, false, 0);
                }
                if (turn != 0 && i == frames - std::abs(turn)) game.key(turn > 0 ? 0x4D : 0x4B, true, true, 0);
                game.update(kFrameUs);
                if (lighting) game.render(screen, &stats);
            }
            if (!wav.empty()) write_wav(wav, game.captured_sound(), AsylumMixer::kMixRate);
            if (!save_to.empty()) {
                const auto dir = std::filesystem::temp_directory_path() / "crusader-save-to";
                std::filesystem::remove_all(dir);
                std::filesystem::create_directories(dir);
                game.set_save_dir(dir);
                game.set_save_name(1, save_to.stem().string());
                game.save_game(1);
                std::filesystem::copy_file(dir / "SAVEGAME.1", save_to, std::filesystem::copy_options::overwrite_existing);
                std::filesystem::remove_all(dir);
            }
            if (menu) {
                game.key(0x01, false, true, 0, 0x1B);
                game.mouse_move(320, 240);
            }
            if (menu_news) {
                for (const std::uint8_t scancode : {std::uint8_t{0x4D}, std::uint8_t{0x48}}) {
                    game.key(scancode, true, true, 0);
                    game.key(scancode, true, false, 0);
                }
                game.key(0x1C, false, true, 0, 0x0D);
                game.key(0x1C, false, false, 0);
            }
            if (menu_load) {
                game.key(0x50, true, true, 0);
                game.key(0x1C, false, true, 0, 0x0D);
            }
            if (menu_credits || menu_no_limit) {
                game.key(0x4D, true, true, 0);
                game.key(0x4D, true, false, 0);
                game.key(0x50, true, true, 0);
                game.key(0x50, true, false, 0);
            }
            if (menu_credits) {
                game.key(0x50, true, true, 0);
                game.key(0x50, true, false, 0);
                game.key(0x1C, false, true, 0, 0x0D);
                game.key(0x1C, false, false, 0);
                for (int i = 0; i < frames; ++i) game.update(kFrameUs);
            }
            if (menu_options) {
                game.key(0x4D, true, true, 0);
                game.key(0x4D, true, false, 0);
                game.key(0x1C, false, true, 0, 0x0D);
                game.key(0x1C, false, false, 0);
            }
            if (menu_gamepad || menu_display) {
                game.mouse_move(440, 330);
                game.mouse_button(1, true, 440, 330);
                game.mouse_button(1, false, 440, 330);
                auto press = [&](std::uint8_t scancode, std::uint8_t ascii) {
                    game.key(scancode, scancode != 0x1C, true, 0, ascii);
                    game.key(scancode, scancode != 0x1C, false, 0);
                };
                if (menu_display) press(0x50, 0);
                press(0x1C, 0x0D);
                if (menu_gamepad) press(0x1C, 0x0D);
            }
            if (menu_new) {
                game.key(0x1C, false, true, 0, 0x0D);
                game.key(0x1C, false, false, 0);
            }
            game.render(screen, &stats);
            if (perf) {
                PerfOverlay overlay;
                std::vector<std::uint32_t> lit;
                const std::uint64_t t0 = SDL_GetPerformanceCounter();
                game.render_lit(screen, lit);
                const double light_ms =
                    1000.0 * double(SDL_GetPerformanceCounter() - t0) / double(SDL_GetPerformanceFrequency());
                overlay.add({500, 0, 0, light_ms, 0}, game.lighting());
                overlay.draw(screen, game.fonts(), game.palette(), perf_details(game, screen, lighting_gpu.get()));
            }
            std::vector<std::uint32_t> lit;
            const bool lit_frame = game.render_lit(screen, lit);
            if (game.render_laser(screen, lit, lit_frame) || lit_frame) {
                std::vector<std::uint8_t> rgb(lit.size() * 3);
                for (std::size_t i = 0; i < lit.size(); ++i) {
                    rgb[i * 3] = static_cast<std::uint8_t>(lit[i] >> 16);
                    rgb[i * 3 + 1] = static_cast<std::uint8_t>(lit[i] >> 8);
                    rgb[i * 3 + 2] = static_cast<std::uint8_t>(lit[i]);
                }
                write_png_rgb(png, screen.width, screen.height, rgb.data());
            } else {
                write_png(png, screen, game.palette());
            }
            std::printf("%s\n", diagnostics(game, stats, 0).c_str());
            for (const auto& [n, calls] : game.machine().unbound_intrinsic_calls()) {
                std::printf("  missing intrinsic 0x%03X: %u calls\n", n, calls);
            }
            print_faults(game);
            return game.machine().faults().empty() ? 0 : 2;
        }

        game.set_config_file(data / "CRUSADER.CFG");
        if (game.config().fullscreen) fullscreen = true;
        #ifdef __ANDROID__
        SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
        #endif
        SdlPresenter presenter(kWindowTitle, Game::kScreenWidth, Game::kScreenHeight, 2, fullscreen);
        presenter.set_gamma(gamma);
        install_real_shift();
#ifndef __ANDROID__
        if (!classic && !fullscreen) presenter.maximize();
#endif
        bool maximize_on_window = !classic && fullscreen;
        std::vector<std::uint32_t> lit;
        auto fit_screen = [&]() {
            if (!classic && game.config().widescreen_16_9) {
                constexpr int kWideW = 854;  // 480 * 16 / 9, even for exact ui_x_ = 107
                constexpr int kWideH = Game::kScreenHeight;
                game.set_view_zoom_limit(100);
                if (screen.width != kWideW || screen.height != kWideH) {
                    screen = Surface8(kWideW, kWideH);
                    presenter.resize(kWideW, kWideH);
                }
                return;
            }
            int w = 0, h = 0;
            presenter.output_size(&w, &h);
            if (classic || !game.config().native_resolution) w = Game::kScreenWidth, h = Game::kScreenHeight;
            const int limit = std::max(100, std::min(w * 100 / Game::kScreenWidth, h * 100 / Game::kScreenHeight));
            game.set_view_zoom_limit(limit);
            int scale = limit / 100 * 100;
            if (const int zoom = game.config().view_zoom_pct) scale = zoom <= limit ? zoom : scale;
            const int vw = std::max(Game::kScreenWidth, w * 100 / scale), vh = std::max(Game::kScreenHeight, h * 100 / scale);
            if (vw != screen.width || vh != screen.height) {
                screen = Surface8(vw, vh);
                presenter.resize(vw, vh);
            }
        };
        std::unique_ptr<SdlAudio> audio;
        if (game.audio()) {
            audio = std::make_unique<SdlAudio>(game.audio()->mixer);
            game.set_audio_device(audio->ok());
        }
        SDL_ShowCursor(SDL_DISABLE);
        bool relative_mouse = false;
        Gamepad gamepad;
        gamepad.init();
        game.set_vibration_handler([&gamepad](std::uint16_t low, std::uint16_t high, std::uint32_t duration) {
            gamepad.rumble(low, high, duration);
        });
        const bool pad_debug = std::getenv("CRUSADER_PAD_DEBUG") != nullptr;
        if (pad_debug) std::setvbuf(stdout, nullptr, _IONBF, 0);
        gamepad.set_settings(&game.config().pad);
        KeyRemap remap;
        remap.set_settings(&game.config().keys);
        key_char_hook = &key_char;
        std::uint64_t last = SDL_GetPerformanceCounter();
        const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
        double fps = 0;
        PerfOverlay overlay;
        PerfOverlay::Frame frame_times;
        const auto ms = [freq](std::uint64_t from, std::uint64_t to) { return 1000.0 * double(to - from) / freq; };
        bool running = true;
        while (running) {
        #ifdef __ANDROID__
            bool ui_state_sent = false;
            bool last_in_play = false;
            bool last_physical_pad = false;
            bool vpad_aim_was_active = false;
            int vpad_right_x = 0, vpad_right_y = 0;
        #endif
        bool running = true;
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                remap.set_play(game.mouse_in_play());
                if (ev.type == SDL_QUIT || ev.type == SDL_APP_TERMINATING) running = false;
#ifdef __ANDROID__
                if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && ev.key.keysym.scancode == SDL_SCANCODE_AC_BACK) {
                    if (!ev.key.repeat) game.key(0x01, false, ev.type == SDL_KEYDOWN, 0, 0x1B);
                    continue;
                }
#endif
                if (gamepad.feed(ev)) {
                    if (gamepad.quit_requested()) running = false;
                    continue;
                }
                if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && ev.key.keysym.scancode == SDL_SCANCODE_F11) {
                    if (ev.type == SDL_KEYDOWN && !ev.key.repeat) perf = !perf;
                    continue;
                }
                if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && ev.key.keysym.sym == SDLK_RETURN &&
                    (ev.key.keysym.mod & KMOD_ALT)) {
                    if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                        const bool on = presenter.toggle_fullscreen();
                        game.remember_fullscreen(on);
                        if (!on && maximize_on_window) {
                            presenter.maximize();
                            maximize_on_window = false;
                        }
                    }
                    continue;
                }
                if (game.waiting_for_key()) {
                    if (ev.type == SDL_KEYDOWN && !ev.key.repeat && ev.key.keysym.scancode != SDL_SCANCODE_ESCAPE) {
                        if (auto k = translate_key(ev)) {
                            game.key_input(key_input(k->scancode, k->extended));
                            continue;
                        }
                    }
                    if (ev.type == SDL_MOUSEBUTTONDOWN) {
                        if (auto m = translate_mouse(ev); m && m->button) {
                            game.key_input(kInputMouse + m->button);
                            continue;
                        }
                    }
                }
                if (auto k = translate_key(ev)) {
                    if (pad_debug) std::printf("[key] sdl keyboard %02x%s %s%s\n", k->scancode, k->extended ? " ext" : "", k->pressed ? "down" : "up", k->shift() ? " shift" : "");
                    for (const KeyEvent& r : remap.key(*k)) game.key(r.scancode, r.extended, r.pressed, r.flags, r.ascii);
                }
                if (auto m = translate_mouse(ev)) {
                    if (m->kind != MouseEvent::Kind::Move) {
                        std::vector<KeyEvent> keys;
                        if (remap.mouse_button(m->button, m->kind == MouseEvent::Kind::ButtonDown, &keys)) {
                            for (const KeyEvent& r : keys) game.key(r.scancode, r.extended, r.pressed, r.flags, r.ascii);
                            continue;
                        }
                    }
                    if (relative_mouse) {
                        const bool move = m->kind == MouseEvent::Kind::Move;
                        m->x = game.cursor().x() + (move ? m->dx : 0);
                        m->y = game.cursor().y() + (move ? m->dy : 0);
                    } else {
                        m->x -= game.ui_x();
                        m->y -= game.ui_y();
                    }
                    if (m->kind == MouseEvent::Kind::Move) game.mouse_move(m->x, m->y);
                    else game.mouse_button(m->button, m->kind == MouseEvent::Kind::ButtonDown, m->x, m->y);
                }
            }
            const std::uint64_t now = SDL_GetPerformanceCounter();
            const double seconds = static_cast<double>(now - last) / freq;
            last = now;
            fps = fps * 0.95 + (seconds > 0 ? 0.05 / seconds : 0);

            #ifdef __ANDROID__
            {
                std::vector<VirtualPadEvent> vpad;
                {
                    const std::lock_guard<std::mutex> lock(g_virtual_pad_mutex);
                    vpad.swap(g_virtual_pad_queue);
                }
                for (const VirtualPadEvent& ve : vpad) {
                    if (ve.is_axis) {
                        if (ve.code == SDL_CONTROLLER_AXIS_RIGHTX) vpad_right_x = ve.value;
                        else if (ve.code == SDL_CONTROLLER_AXIS_RIGHTY) vpad_right_y = ve.value;
                        gamepad.inject_axis(ve.code, ve.value);
                    } else {
                        gamepad.inject_button(ve.code, ve.value != 0);
                    }
                }
                // Ready the weapon on the rising edge of the virtual aim stick even if
                // Directional Aim is turned off (when Directional Aim is on, draw_on_aim handles it).
                const bool vpad_aim_now = (vpad_right_x != 0 || vpad_right_y != 0);
                if (vpad_aim_now && !vpad_aim_was_active && game.mouse_in_play() && !game.weapon_out() &&
                    game.config().draw_on_aim && !game.config().directional_aim) {
                    game.key(0x39, false, true, 0, ' ');
                    game.key(0x39, false, false, 0);
                }
                vpad_aim_was_active = vpad_aim_now;

                const bool cur_in_play = game.mouse_in_play();
                const bool cur_physical_pad = gamepad.connected();
                if (!ui_state_sent || cur_in_play != last_in_play || cur_physical_pad != last_physical_pad) {
                    ui_state_sent = true;
                    last_in_play = cur_in_play;
                    last_physical_pad = cur_physical_pad;
                    notify_android_ui_state(cur_in_play, cur_physical_pad);
                }
            }
            #endif


            
            gamepad.update(SDL_GetTicks());
            gamepad.set_menu(!game.mouse_in_play());
            gamepad.set_capture(game.waiting_for_pad());
            gamepad.set_directional(game.config().directional_move);
            gamepad.set_directional_aim(game.config().directional_aim);
            gamepad.set_weapon_out(game.weapon_out());
            double aim_deg = 0;
            const bool aim_pushed = gamepad.aim_stick(&aim_deg);
            game.set_aim_stick(aim_pushed, aim_deg);
            for (int b : gamepad.take_captured()) game.pad_button(b);
            for (const KeyEvent& k : gamepad.take_keys()) {
                if (pad_debug) std::printf("[key] pad %02x%s %s\n", k.scancode, k.extended ? " ext" : "", k.pressed ? "down" : "up");
                game.key(k.scancode, k.extended, k.pressed, k.flags, k.ascii);
            }
            if (int dx, dy; (gamepad.mouse_motion(seconds, &dx, &dy), dx || dy)) {
                game.mouse_move(game.cursor().x() + dx, game.cursor().y() + dy);
            }

            const std::uint64_t t_update = SDL_GetPerformanceCounter();
            game.update(static_cast<std::uint32_t>(seconds * 1'000'000));
            frame_times.update = ms(t_update, SDL_GetPerformanceCounter());
            if (game.quit_requested()) running = false;
#ifndef __ANDROID__
            if (game.mouse_in_play() != relative_mouse) {
                relative_mouse = game.mouse_in_play();
                SDL_SetRelativeMouseMode(relative_mouse ? SDL_TRUE : SDL_FALSE);
                if (!relative_mouse) presenter.warp_mouse(game.cursor().x() + game.ui_x(), game.cursor().y() + game.ui_y());
            }
#endif
            fit_screen();
            presenter.set_smooth(game.config().smooth_scaling && !game.original_view());
            start_lighting_gpu();
            const std::uint64_t t_draw = SDL_GetPerformanceCounter();
            game.render(screen, &stats);
            frame_times.draw = ms(t_draw, SDL_GetPerformanceCounter());
            if (perf) overlay.draw(screen, game.fonts(), game.palette(), perf_details(game, screen, lighting_gpu.get()));
            if (debug_title) {
                int ow = 0, oh = 0;
                presenter.output_size(&ow, &oh);
                char size[64];
                std::snprintf(size, sizeof size, "  view %dx%d in %dx%d", screen.width, screen.height, ow, oh);
                presenter.set_title(diagnostics(game, stats, fps) + size);
            }
            const std::uint64_t t_light = SDL_GetPerformanceCounter();
            const bool lit_frame = game.render_lit(screen, lit);
            const bool argb_frame = game.render_laser(screen, lit, lit_frame) || lit_frame;
            const std::uint64_t t_present = SDL_GetPerformanceCounter();
            if (argb_frame) presenter.present_argb(lit.data(), screen.width, screen.height);
            else presenter.present(screen, game.palette());
            frame_times.light = ms(t_light, t_present);
            frame_times.present = ms(t_present, SDL_GetPerformanceCounter());
            frame_times.total = seconds * 1000.0;
            overlay.add(frame_times, lit_frame ? game.lighting() : nullptr);
        }
        print_faults(game);
        restart = game.restart_requested();
        if (!restart) return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "error: %s", e.what());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "crusader-no-remorse", e.what(), nullptr);
        return 1;
    }
#ifndef __ANDROID__
    if (!relaunch(exe, argc, argv)) {
        std::fprintf(stderr, "the update is installed, but %s could not be started again: start it by hand\n",
                     exe.string().c_str());
        return 1;
    }
#endif
    return 0;
}
