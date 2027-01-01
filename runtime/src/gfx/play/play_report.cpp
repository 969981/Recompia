// SPDX-License-Identifier: GPL-3.0-or-later
// Play mode: "Report a bug" while playing. The player types one line into the overlay's on-screen keyboard (services_api.h swkbdui) and the
// launcher does the rest: it gathers the logs, takes personal data out and sends them. The two talk through files in a folder the launcher
// names ([report] dir, its NXRT_REPORT_DIR): `<id>.request`, with `<id>.png` when the player ticked the picture, is answered by
// `<id>.result`, and `texts.txt` holds the texts in the player's language. Nothing here gathers or sends anything, and without the folder
// (a launcher that cannot send) there is no report key and no button.
#include "play_state.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <system_error>

#include "nxrt/file_write.h"
#include "nxrt/notices.h"
#include "nxrt/screenshot.h"
#include "nxrt/text.h"

namespace nxrt::play {
using namespace detail;
namespace detail {
namespace {

using Clock = std::chrono::steady_clock;
constexpr uint32_t kMaxLine = 300;                    // characters, the launcher's own limit
constexpr size_t kMinLine = 4;                        // UTF-8 bytes, since two Chinese letters can be a whole answer. F1 also opens the
                                                      // settings: one letter typed to get past the question is no report
constexpr auto kPictureWait = std::chrono::seconds(8);
constexpr auto kLauncherWait = std::chrono::seconds(30);   // the launcher looks every two seconds; a request still there then waits for its next start
constexpr auto kAnswerWait = std::chrono::minutes(5);

std::atomic<bool> g_box{false};      // the question is open
std::atomic<bool> g_wanted{false};   // the settings page's button: opened at the next frame, on the main thread

std::string folder() { return config_get_str("report", "dir", ""); }

// A text by the launcher's key (launcher/src/report-texts.js), with our own English for a missing one and for letters the font lacks.
struct Text {
    const char* key;
    const char* english;
};
constexpr Text kTitle = {"title", "Report a bug"};
constexpr Text kAbout = {"about", "This sends your line, the logs, the game settings and facts about this PC (system, graphics card) to the developers. "
                                  "Names, room codes and IP addresses are taken out first."};
constexpr Text kAgain = {"again", "Press {key} again for the settings."};
constexpr Text kGuide = {"guide", "In a few words: what happened, and where?"};
constexpr Text kSend = {"send", "Send"};
constexpr Text kPicture = {"picture", "Add a picture of the game"};
constexpr Text kSending = {"sending", "Sending the report..."};
constexpr Text kSent = {"sent", "Report {number} was sent. Thank you."};
constexpr Text kKept = {"kept", "There is no connection right now. The report is sent later."};
constexpr Text kClosed = {"closed", "The report is sent when the launcher is open."};
constexpr Text kSaved = {"saved", "The report could not be sent. The logs are saved in {path}."};
constexpr Text kFailed = {"failed", "The report could not be sent."};

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

void remove_file(const std::string& path) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

std::string filled(std::string s, const std::string& name, const std::string& value) {
    if (const size_t at = name.empty() ? std::string::npos : s.find(name); at != std::string::npos) s.replace(at, name.size(), value);
    return s;
}

class Texts {
public:
    explicit Texts(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        for (std::string line; std::getline(in, line);)
            if (const size_t tab = line.find('\t'); tab != std::string::npos) by_key_[line.substr(0, tab)] = text::trim(line.substr(tab + 1));
    }
    std::string get(const Text& t) const {
        const auto it = by_key_.find(t.key);
        return it == by_key_.end() || it->second.empty() ? t.english : it->second;
    }
    void toast(const Text& t, double seconds, const std::string& name = {}, const std::string& value = {}) const {
        notices::post_with_fallback("report", filled(get(t), name, value), filled(t.english, name, value), seconds);
    }

private:
    std::map<std::string, std::string> by_key_;
};

// The game's picture without our menus, complete on disk when this returns true (a PNG ends with its IEND chunk).
bool take_picture(const std::string& base) {
    const std::string png = base + ".png";
    bool done = false;
    if (screenshot::request(png.c_str(), true)) {
        const std::string end("IEND\xAE\x42\x60\x82", 8);
        for (const auto until = Clock::now() + kPictureWait; !done && Clock::now() < until;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            std::ifstream in(png, std::ios::binary);
            std::string tail(end.size(), '\0');
            done = in.seekg(-static_cast<std::streamoff>(end.size()), std::ios::end) && in.read(tail.data(), static_cast<std::streamsize>(tail.size())) && tail == end;
        }
    }
    // an HDR capture also writes its measurements next to the picture
    remove_file(base + ".hdrmap.png");
    remove_file(base + ".pfm");
    if (!done) remove_file(png);
    return done;
}

void show_result(const Texts& texts, const std::string& result) {
    const size_t tab = result.find('\t');
    const std::string what = result.substr(0, tab), value = tab == std::string::npos ? std::string() : text::trim(result.substr(tab + 1));
    if (what == "sent") texts.toast(kSent, 10, "{number}", value);
    else if (what == "kept") texts.toast(kKept, 10);
    else if (what == "saved") texts.toast(kSaved, 20, "{path}", value);
    else texts.toast(kFailed, 10);
}

// The whole report, on its own thread: the question waits for the player, and the game goes on while the launcher sends.
void report_thread(std::string dir, std::string id, std::string settings_key) {
    const Texts texts(dir + "/texts.txt");
    services::swkbdui::Request r;
    r.title = texts.get(kTitle);
    r.header = texts.get(kAbout);
    if (!settings_key.empty()) r.sub = filled(texts.get(kAgain), "{key}", settings_key);
    r.ok_text = texts.get(kSend);
    r.check = texts.get(kPicture);
    r.max_len = kMaxLine;
    r.min_len = 2;
    r.guide = texts.get(kGuide);
    std::string line;
    bool picture = false;
    const bool send = services::swkbdui::ask(r, &line, &picture);
    g_box.store(false);
    line = text::trim(line);
    if (send && line.size() < kMinLine) texts.toast(kGuide, 10);   // the keyboard counts spaces and letters, not bytes
    if (!send || line.size() < kMinLine) {
        NXLOG_I(kTag, "report %s: not sent", id.c_str());
        return;
    }

    const std::string base = dir + "/" + id;
    texts.toast(kSending, 60);
    if (picture && !take_picture(base)) NXLOG_W(kTag, "report %s: no picture", id.c_str());
    NXLOG_I(kTag, "report %s: handed to the launcher", id.c_str());
    log_flush();   // before the request: the launcher reads the log as soon as it sees one
    std::string err;
    if (!write_file_atomic(base + ".request", "text\t" + line + "\n", &err)) {
        NXLOG_W(kTag, "report %s: %s", id.c_str(), err.c_str());
        remove_file(base + ".png");
        texts.toast(kFailed, 10);
        return;
    }
    const auto start = Clock::now();
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (const std::string result = read_file(base + ".result"); !result.empty()) {
            remove_file(base + ".result");
            NXLOG_I(kTag, "report %s: %s", id.c_str(), result.substr(0, result.find('\t')).c_str());
            show_result(texts, result);
            return;
        }
        const auto waited = Clock::now() - start;
        std::error_code ec;
        if (waited > kAnswerWait || (waited > kLauncherWait && std::filesystem::exists(base + ".request", ec))) {
            NXLOG_I(kTag, "report %s: no answer from the launcher yet", id.c_str());
            texts.toast(kClosed, 10);
            return;
        }
    }
}

// Main thread. The press is marked in the log at once: what the player saw happened just before it.
void open_box() {
    G& st = g();
    const std::string dir = folder();
    if (dir.empty() || !st.overlay || st.overlay->quit_prompt_open() || st.overlay->keyboard_open() || g_box.exchange(true)) return;
    char id[32];
    std::snprintf(id, sizeof id, "%llx", static_cast<unsigned long long>(
                                             std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
    NXLOG_I(kTag, "======== report %s: the player pressed Report a bug here ========", id);
    log_flush();
    const InputId& key = st.settings.report.key;
    const bool opens_settings = key.kind == InKind::Key && key.code == st.overlay->toggle_scancode();
    std::thread(report_thread, dir, std::string(id), opens_settings ? input_name(key) : std::string()).detach();
}

}  // namespace

bool report_ready() { return g().overlay && !folder().empty(); }
void report_request() { g_wanted.store(true); }

void report_frame() {
    G& st = g();
    if (!g_wanted.exchange(false) || !st.overlay) return;
    st.overlay->set_visible(false);
    open_box();
}

// The report key. It may be the key that opens the settings (both are F1 by default): it then opens the report first, a second press goes
// on to the settings, and it still closes them.
bool report_key_event(const input::Event& e) {
    G& st = g();
    const InputId& key = st.settings.report.key;
    if ((e.type != input::EventType::KeyDown && e.type != input::EventType::KeyUp) || key.kind != InKind::Key || e.u.key.scancode != key.code) return false;
    if (!report_ready() || st.overlay->visible() || st.overlay->quit_prompt_open()) return false;
    const bool pressed = e.type == input::EventType::KeyDown && !(e.flags & input::kFlagRepeat);
    if (st.overlay->keyboard_open()) {
        // Only our own question has the box to tick. Ours may still wait behind one of the game's (a name), which this key must not cancel.
        services::swkbdui::Request open;
        const uint64_t id = services::swkbdui::pending(&open);
        if (!g_box.load() || open.check.empty() || key.code != st.overlay->toggle_scancode()) return false;   // typed into the question that is open
        if (pressed) {
            NXLOG_I(kTag, "report: closed with the key, the settings open");
            services::swkbdui::answer(id, false, "");
            st.overlay->set_visible(true);
        }
        return true;
    }
    if (pressed) open_box();
    return true;   // never reaches the game (press, repeat and release)
}

}  // namespace detail
}  // namespace nxrt::play
