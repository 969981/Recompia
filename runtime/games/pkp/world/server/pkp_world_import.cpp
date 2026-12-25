// SPDX-License-Identifier: GPL-3.0-or-later
// World server: proper single-player save import (pkp_world_import.h).
#include "world/server/pkp_world_import.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "nxrt/log.h"
#include "nxrt/text.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_records.h"
#include "world/server/pkp_world_shared_bags.h"
#include "world/server/pkp_world_snapshot.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_v2_bag.h"

namespace nxrt::games::pkp::world::server::world_import {
namespace {

using proto::kTag;
namespace L = layout;
constexpr const char* kFirstBoot = "first boot";

std::mutex g_mu;
uint64_t g_base = 0;
std::string g_configured_uuid;
bool g_pending = false;
std::string g_override_uuid;
std::string g_reason;
std::vector<std::string> g_notes;

std::string hex16(const uint8_t raw[16]) {
    char buf[33];
    for (int i = 0; i < 16; ++i) std::snprintf(buf + i * 2, 3, "%02x", raw[i]);
    buf[32] = '\0';
    return buf;
}

bool all_zero(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (p[i]) return false;
    return true;
}

void push_note(std::string line) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_notes.push_back(std::move(line));
}

// The character's name, as core/pkp_save_uuid.cpp reads it from the file: the first language that has one. The system data's name is
// the account's, often only the placeholder, and serves when the character has none. Empty: no real name.
std::string read_player_name(uint64_t root) {
    const auto name_at = [&](uint64_t at, uint64_t size) {
        if (!guest::ok(root + at, size)) return std::string();
        const char* p = reinterpret_cast<const char*>(root + at);
        const std::string name = text::trim(std::string(p, strnlen(p, size)));
        return name == proto::kPlaceholderName ? std::string() : name;
    };
    for (uint32_t i = 0; i < L::kPlayerNameLangs; ++i)
        if (std::string name = name_at(L::kPlayerNameRaw + i * L::kPlayerNameRawStride, L::kPlayerNameRawStride); !name.empty()) return name;
    return name_at(L::kOwnPlayerName, L::kOwnPlayerNameSize);
}

// What an import took out of the world on the game thread; the records belong to the main thread.
struct Taken {
    bool ok = false;
    std::string uuid, name, reason;
    std::vector<uint8_t> look;
    std::optional<bag::Contents> bag;
    bool v2_bag = false;   // it is the owner's real one from the first online co-op
};
std::vector<Taken> g_taken;   // g_mu

// A world made from a save of the first online co-op: the owner's real bag lies in a file of its own, the one in the save can be far
// older. Without that file, or with a damaged one, the save's own bag stays in `b`. True when `b` has the items of the file.
bool take_v2_bag(bag::Contents* b) {
    const std::filesystem::path file = save_files::save_dir() / "world-server" / v2_bag::kOwnerFile;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec) && !ec) {
        NXLOG_I(kTag, "import: the owner's bag is the one in the save (%d stacks); the world has no bag file of the first online co-op", bag::used(b->slots));
        return false;
    }
    const int in_save = bag::used(b->slots);
    std::string why;
    if (!v2_bag::read(file, &b->slots, &why)) {
        NXLOG_W(kTag, "import: the owner's bag is the one in the save (%d stacks): the bag file of the first online co-op (%s) is not used: %s", in_save,
                save_files::u8(file).c_str(), why.c_str());
        push_note("import: the bag file of the first online co-op cannot be read; the owner gets the bag in the save");
        return false;
    }
    NXLOG_I(kTag, "import: the owner's bag is the bag file of the first online co-op (%d stacks), not the one in the save (%d stacks); the coins are the save's",
            bag::used(b->slots), in_save);
    return true;
}

Taken take_out(uint64_t base, const std::string& uuid_in, const std::string& reason) {
    Taken t;
    t.reason = reason;
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    if (!root || !guest::ok(root + L::kOwnUserId, 16)) {
        NXLOG_W(kTag, "import (%s): save root not ready; skipped", reason.c_str());
        push_note("import failed: save root not ready");
        return t;
    }

    uint8_t save_uid_raw[16] = {};
    std::memcpy(save_uid_raw, reinterpret_cast<const void*>(root + L::kOwnUserId), 16);
    std::string uuid = text::lower(text::trim(uuid_in));
    const std::string own = all_zero(save_uid_raw, 16) ? "" : hex16(save_uid_raw);
    const char* why = uuid.empty() ? "the save's own ID, no other was named" : uuid == own ? "the named ID, also the save's own" : "the named ID";
    NXLOG_I(kTag, "import (%s): the character in this world goes to %s (%s); the save's own ID is %s", reason.c_str(),
            uuid.empty() ? (own.empty() ? "nobody" : own.c_str()) : uuid.c_str(), why, own.empty() ? "missing" : own.c_str());
    if (uuid.empty()) {
        uuid = own;
    } else if (!proto::valid_uuid(uuid)) {
        NXLOG_W(kTag, "import (%s): invalid UUID '%s' (must be 32 hex digits)", reason.c_str(), uuid.c_str());
        push_note("import failed: UUID must be 32 hex digits");
        return t;
    }
    if (!proto::valid_uuid(uuid)) {
        NXLOG_W(kTag, "import (%s): no valid importer UUID in config or save (R+0x13d3a89 is zero); pass world_import_uuid or 'import <uuid>'",
                reason.c_str());
        push_note("import skipped: no valid UUID found in save (pass 'import <32-hex-uuid>')");
        return t;
    }

    t.ok = true;
    t.uuid = uuid;
    t.name = read_player_name(root);

    // 1. The look (m_CharacterCreate[0])
    if (guest::ok(root + L::kLookRecords + L::kLookPayload, L::kLookBytes)) {
        t.look.resize(L::kLookBytes);
        std::memcpy(t.look.data(), reinterpret_cast<const void*>(root + L::kLookRecords + L::kLookPayload), L::kLookBytes);
        if (all_zero(t.look.data(), t.look.size())) t.look.clear();
    }

    // 2. Cut bag + money out of the world singleton, then clear it. The player gets them from the bags of those who are away. Nothing in
    // it (this world was imported before): the player keeps the bag it has.
    bag::Contents b;
    const bool up = bag::read(base, &b);
    const bool v2 = up && reason == kFirstBoot && take_v2_bag(&b);   // a later import finds a world that is played already
    if (up && (v2 || bag::used(b.slots) || b.money)) {
        shared_bags::offline(uuid, b);
        bag::Contents empty;
        empty.money = 0;
        empty.slots.assign(proto::kBagSlots, proto::BagSlot{});
        bag::write(base, empty);
        t.bag = std::move(b);
        t.v2_bag = v2;
    }
    return t;
}

void put_in_record(const Taken& t, double now_s) {
    // The world owner made this character in the world itself, so it counts as chosen; what the world has no usable value for does not,
    // and the owner's game asks for it. What a player chose here already stays.
    const records::Record* prev = records::find(t.uuid);
    const bool keep_name = prev && !prev->name.empty() && (prev->name_chosen || t.name.empty());
    const std::string name = keep_name ? prev->name : t.name.empty() ? std::string(proto::kPlaceholderName) : t.name;
    records::Record& rec = records::touch(t.uuid, name);
    const bool look = !rec.look_chosen && !t.look.empty() && records::set_look(t.uuid, t.look, "world import");
    records::set_chosen(t.uuid, !t.name.empty(), look);
    if (!rec.name_chosen || !rec.look_chosen)
        NXLOG_W(kTag, "import (%s): name %s, look %s: the owner's game asks for what is missing", t.reason.c_str(),
                rec.name_chosen ? "chosen" : "missing in the world", rec.look_chosen ? "chosen" : "missing in the world or not usable");
    if (t.bag) {
        // A bag the game thread reported since then, for an owner who is here already, is newer.
        if (!rec.has_bag || t.reason == "console") records::set_bag(t.uuid, *t.bag, "world import");
        if (t.v2_bag) records::set_carried(t.uuid, records::kCarriedByImport);
        rec.saved_bag = {*t.bag, rec.carried};   // written now: the world file on disk still holds its own copy, which no player uses
    }
    const int items_moved = t.bag ? bag::used(t.bag->slots) : 0;
    const uint32_t money_moved = t.bag ? t.bag->money : 0;
    records::flush(now_s, true, "world import");
    snapshot::ask("world import");

    NXLOG_I(kTag, "import (%s): moved %s (%s): %d bag stacks, %u coins into player record; cleared world singleton bag/money",
            t.reason.c_str(), rec.name.c_str(), t.uuid.c_str(), items_moved, money_moved);
    char note[256];
    std::snprintf(note, sizeof note, "import: moved %s (%s): %d bag stacks, %u coins",
                  rec.name.c_str(), t.uuid.substr(0, 8).c_str(), items_moved, money_moved);
    push_note(note);
}

}  // namespace

void start(uint64_t base, const std::string& configured_uuid) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_base = base;
    g_configured_uuid = text::lower(text::trim(configured_uuid));
    g_override_uuid.clear();
    g_notes.clear();
    g_taken.clear();
    std::error_code ec;
    g_pending = !std::filesystem::exists(save_files::from_u8(records::path()), ec) && !ec;
    g_reason = g_pending ? kFirstBoot : "";
    if (g_pending) NXLOG_I(kTag, "import: world-server/players.txt not found (first boot or removed): the save import runs once the world is up");
    records::hold_file(g_pending);
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_base = 0;
    g_pending = false;
}

std::string request(const std::string& uuid_override) {
    const std::string clean = text::lower(text::trim(uuid_override));
    if (!clean.empty() && !proto::valid_uuid(clean))
        return "import: UUID must be 32 hex digits (or omit it to use the save's own UUID)";
    std::lock_guard<std::mutex> lk(g_mu);
    g_pending = true;
    g_override_uuid = clean;
    g_reason = "console";
    return "importing save into player record on the next game frame (the result follows)";
}

void game_frame(bool world_up) {
    if (!world_up) return;
    uint64_t base = 0;
    std::string uuid, reason;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_base || !g_pending) return;
        g_pending = false;
        base = g_base;
        uuid = !g_override_uuid.empty() ? g_override_uuid : g_configured_uuid;
        reason = g_reason;
        g_override_uuid.clear();
    }
    Taken t = take_out(base, uuid, reason);
    std::lock_guard<std::mutex> lk(g_mu);
    g_taken.push_back(std::move(t));
}

void frame(double now_s) {
    std::vector<Taken> taken;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        taken.swap(g_taken);
    }
    for (const Taken& t : taken) {
        records::hold_file(false);
        if (t.ok) put_in_record(t, now_s);
    }
}

std::vector<std::string> take_notes() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<std::string> out;
    out.swap(g_notes);
    return out;
}

}  // namespace nxrt::games::pkp::world::server::world_import
