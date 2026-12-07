// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: hello, welcome, the exact-build check and the refusal codes (pkp_world_proto.h).
// Hello  = u16 protocol, then (this protocol only) str runtime build, str main build, str sites, str uuid, str name, str password.
// Welcome = u8 slot, u8 max players, u8 players, u32 session, u16 tick Hz.
#include "world/proto/pkp_world_proto.h"

#include "nxrt/build_id.h"
#include "nxrt/module.h"

#ifndef PKP_SITES_HASH
#define PKP_SITES_HASH "unknown"
#endif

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
        case kByeServerStopping: return "server stopping";
        case kByeClientQuit: return "client quit";
        case kByeSlotLost: return "slot lost";
        case kByeKicked: return "kicked";
        case kByeNoSnapshot: return "no snapshot";
        case kByeBadSnapshot: return "bad snapshot";
        default: return "?";
    }
}

std::vector<uint8_t> encode(const Hello& h) {
    Writer w;
    w.u16(h.protocol).str(h.runtime_build).str(h.main_build).str(h.sites).str(h.uuid).str(h.name).str(h.password);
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
    if (!r.done()) {
        *why = r.ok ? "hello has " + std::to_string(b.size() - r.o) + " trailing bytes" : "hello cut short (" + std::to_string(b.size()) + " bytes)";
        return false;
    }
    return true;
}

std::vector<uint8_t> encode(const Welcome& w) {
    Writer x;
    x.u8(w.slot).u8(w.max_players).u8(w.players).u32(w.session).u16(w.tick_hz);
    return std::move(x.b);
}

bool decode(const std::vector<uint8_t>& b, Welcome* w, std::string* why) {
    Reader r(b.data(), b.size());
    w->slot = r.u8();
    w->max_players = r.u8();
    w->players = r.u8();
    w->session = r.u32();
    w->tick_hz = r.u16();
    if (!r.done()) {
        *why = "welcome of " + std::to_string(b.size()) + " bytes does not parse";
        return false;
    }
    return true;
}

Hello local_hello(uint64_t main_base) {
    Hello h;
    h.runtime_build = nxrt::runtime_build_id();
    const nxrt::Module* m = nxrt::module_at(main_base);
    h.main_build = m ? m->build_id() : std::string();
    h.sites = PKP_SITES_HASH;
    return h;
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
    if (theirs.runtime_build != ours.runtime_build) {
        differs("runtime build", theirs.runtime_build, ours.runtime_build);
        return kRefuseRuntimeBuild;
    }
    if (theirs.main_build != ours.main_build || ours.main_build.empty()) {
        differs("game build", theirs.main_build, ours.main_build);
        return kRefuseMainBuild;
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

}  // namespace nxrt::games::pkp::world::proto
