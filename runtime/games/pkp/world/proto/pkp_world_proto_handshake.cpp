// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: hello, welcome, the exact-build check and the refusal codes (pkp_world_proto.h).
// Hello  = u16 protocol, then (this protocol only) str runtime build, str main build, str sites, str uuid, str name, str password,
//          str look (raw bytes; empty or the kLookBytes), u8 own name, str shared mods.
// Welcome = u8 slot, u8 max players, u8 players, u32 session, u16 tick Hz, str name, u8 flags, u8 count of closed messages x {u32 type, u64 open kinds},
//          str v2 group.
// local_hello() (this process's builds) is in pkp_world_proto_local.cpp, so a tool that speaks the protocol (the bot client,
// world/bot/) links this file without the game's module table.
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {

const char* code_name(uint16_t code) {
    switch (code) {
        case nxrt::world_link::kRefuseFull: return "transport full";
        case nxrt::world_link::kRefuseNoDecision: return "no handshake answer";
        case nxrt::world_link::kByeUnknownConnection: return "unknown connection";
        case nxrt::world_link::kByeShutdown: return "transport shutdown";
        case kRefuseProtocol: return "protocol version";
        case kRefuseRuntimeBuild: return "runtime build";
        case kRefuseMainBuild: return "game build";
        case kRefuseSites: return "hook sites";
        case kRefusePassword: return "password";
        case kRefuseFull: return "server full";
        case kRefuseSameUuid: return "player already connected";
        case kRefuseBadUuid: return "bad player UUID";
        case kRefuseBadHello: return "bad hello";
        case kRefuseBadRecord: return "unreadable player record";
        case kRefuseMods: return "co-op mods";
        case kByeServerStopping: return "server stopping";
        case kByeClientQuit: return "client quit";
        case kByeSlotLost: return "slot lost";
        case kByeKicked: return "kicked";
        case kByeNoSnapshot: return "no snapshot";
        case kByeBadSnapshot: return "bad snapshot";
        case kByeCarryUnresolved: return "carry unresolved";
        default: return "?";
    }
}

std::vector<uint8_t> encode(const Hello& h) {
    Writer w;
    w.u16(h.protocol).str(h.runtime_build).str(h.main_build).str(h.sites).str(h.uuid).str(h.name).str(h.password);
    w.str(std::string(h.look.begin(), h.look.end())).u8(h.own_name ? 1 : 0).str(h.shared_mods);
    return std::move(w.b);
}

bool decode(const std::vector<uint8_t>& b, Hello* h, std::string* why) {
    Reader r(b.data(), b.size());
    h->protocol = r.u16();
    if (!r.ok) {
        *why = "hello shorter than its protocol version";
        return false;
    }
    if (h->protocol != kProtocolVersion) return true;   // another protocol's layout: only its version is read (check_build refuses it)
    h->runtime_build = r.str();
    h->main_build = r.str();
    h->sites = r.str();
    h->uuid = r.str();
    h->name = r.str();
    h->password = r.str();
    const std::string look = r.str();
    h->look.assign(look.begin(), look.end());
    h->own_name = r.u8() != 0;
    h->shared_mods = r.str();
    if (h->shared_mods.size() > kMaxSharedMods) {
        *why = "co-op mod list too long";
        return false;
    }
    if (!r.done()) {
        *why = r.ok ? "hello has " + std::to_string(b.size() - r.o) + " trailing bytes" : "hello cut short (" + std::to_string(b.size()) + " bytes)";
        return false;
    }
    return true;
}

std::vector<uint8_t> encode(const Welcome& w) {
    Writer x;
    x.u8(w.slot).u8(w.max_players).u8(w.players).u32(w.session).u16(w.tick_hz).str(w.name).u8(w.flags);
    x.u8(static_cast<uint8_t>(w.closed_messages.size()));   // at most the game's 75 types
    for (const Welcome::ClosedMessage& m : w.closed_messages) x.u32(m.type).u64(m.kinds);
    x.str(w.v2_group);
    return std::move(x.b);
}

bool decode(const std::vector<uint8_t>& b, Welcome* w, std::string* why) {
    Reader r(b.data(), b.size());
    w->slot = r.u8();
    w->max_players = r.u8();
    w->players = r.u8();
    w->session = r.u32();
    w->tick_hz = r.u16();
    w->name = r.str();
    w->flags = r.u8();
    w->closed_messages.resize(r.u8());
    for (Welcome::ClosedMessage& m : w->closed_messages) {
        m.type = r.u32();
        m.kinds = r.u64();
    }
    w->v2_group = r.str();
    if (!r.done()) {
        *why = "welcome of " + std::to_string(b.size()) + " bytes does not parse";
        return false;
    }
    return true;
}

// The game version a main build id belongs to, in the words players know it by.
static std::string game_of(const std::string& main_build) {
    if (main_build.starts_with("76a489f3")) return "2.0.1a";
    if (main_build.starts_with("24b7f279")) return "3.0.0";
    return "an unknown version (" + main_build.substr(0, 8) + ")";
}

uint16_t check_build(const Hello& theirs, const Hello& ours, std::string* text) {
    auto differs = [&](const char* what, const std::string& a, const std::string& b) {
        *text = std::string("this server runs another ") + what + " (server " + b.substr(0, 24) + ", yours " + a.substr(0, 24) +
                "): use the same Recompia build as the server";
    };
    if (theirs.protocol != ours.protocol) {
        *text = "this server speaks world protocol " + std::to_string(ours.protocol) + ", yours is " + std::to_string(theirs.protocol) +
                ": use the same Recompia build as the server";
        return kRefuseProtocol;
    }
    // Before the program's own build: two versions of the game keep a world in different places, and that is what the player has to hear.
    if (theirs.main_build != ours.main_build || ours.main_build.empty()) {
        *text = "this server plays game " + game_of(ours.main_build) + ", yours is " + game_of(theirs.main_build) + ": all players need the same game version";
        return kRefuseMainBuild;
    }
    if (theirs.runtime_build != ours.runtime_build) {
        differs("build of the game layer", theirs.runtime_build, ours.runtime_build);
        return kRefuseRuntimeBuild;
    }
    if (theirs.sites != ours.sites) {
        differs("set of hook sites", theirs.sites, ours.sites);
        return kRefuseSites;
    }
    return 0;
}

bool valid_uuid(const std::string& s) {
    if (s.size() != 32) return false;
    bool nonzero = false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        if (c != '0') nonzero = true;
    }
    return nonzero;
}

bool parse_uuid(const std::string& s, uint8_t out[16]) {
    if (!valid_uuid(s)) return false;
    auto nib = [](char c) -> uint8_t { return static_cast<uint8_t>(c >= 'a' ? (c - 'a' + 10) : (c - '0')); };
    for (size_t i = 0; i < 16; ++i)
        out[i] = static_cast<uint8_t>((nib(s[2 * i]) << 4) | nib(s[2 * i + 1]));
    return true;
}

}  // namespace nxrt::games::pkp::world::proto
