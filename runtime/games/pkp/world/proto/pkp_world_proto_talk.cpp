// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: talks, Present and Answer (pkp_world_proto.h, P5a).
//
// Present: u32 talk, u8 type, u8 flags, u8 causer, u8 lane, then by type: Start u16 chara; Message u32 seq, u8 mode, u16 length, the
// message bytes; Choices u32 seq, u8 n, n x (u32 kind, u16 id), the tail bytes, u32 value; Close u8 mode; Cue u32 value; End str why;
// Queued u32 value, str why. Answer: u32 talk, u32 seq, u8 type, u8 index, u16 text id, str text.
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {
namespace {

bool finish(const Reader& r, const char* what, std::string* why) {
    if (r.done()) return true;
    *why = std::string(what) + (r.ok ? " has bytes after its end" : " is cut short");
    return false;
}

}  // namespace

const char* present_name(PresentType t) {
    switch (t) {
        case PresentType::Start: return "start";
        case PresentType::Message: return "message";
        case PresentType::Choices: return "choices";
        case PresentType::Close: return "close";
        case PresentType::Cue: return "cue";
        case PresentType::End: return "end";
        case PresentType::Queued: return "queued";
    }
    return "?";
}

std::vector<uint8_t> encode(const Present& p) {
    Writer w;
    w.u32(p.talk).u8(static_cast<uint8_t>(p.type)).u8(p.flags).u8(p.causer).u8(p.lane);
    switch (p.type) {
        case PresentType::Start: w.u16(p.chara); break;
        case PresentType::Message: {
            const size_t k = p.msg.size() < kMessageBytes ? p.msg.size() : kMessageBytes;
            w.u32(p.seq).u8(p.mode).u16(static_cast<uint16_t>(k)).bytes(p.msg.data(), k);
            break;
        }
        case PresentType::Choices: {
            const size_t k = p.choice_ids.size() < kChoiceMax ? p.choice_ids.size() : kChoiceMax;
            w.u32(p.seq).u8(static_cast<uint8_t>(k));
            for (size_t i = 0; i < k; ++i) w.u32(i < p.choice_kinds.size() ? p.choice_kinds[i] : 0).u16(p.choice_ids[i]);
            w.bytes(p.choice_tail, sizeof p.choice_tail).u32(p.value);
            break;
        }
        case PresentType::Close: w.u8(p.mode); break;
        case PresentType::Cue: w.u32(p.value); break;
        case PresentType::End: w.str(p.why); break;
        case PresentType::Queued: w.u32(p.value).str(p.why); break;
    }
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Present* p, std::string* why) {
    Reader r(body, n);
    p->talk = r.u32();
    const uint8_t t = r.u8();
    p->type = static_cast<PresentType>(t);
    p->flags = r.u8();
    p->causer = r.u8();
    p->lane = r.u8();
    switch (p->type) {
        case PresentType::Start: p->chara = r.u16(); break;
        case PresentType::Message: {
            p->seq = r.u32();
            p->mode = r.u8();
            const size_t k = r.u16();
            if (k > kMessageBytes || !r.need(k)) {
                *why = "a message present of " + std::to_string(k) + " bytes";
                return false;
            }
            p->msg.resize(k);
            r.bytes(p->msg.data(), k);
            break;
        }
        case PresentType::Choices: {
            p->seq = r.u32();
            const size_t k = r.u8();
            if (k > kChoiceMax) {
                *why = "a choices present of " + std::to_string(k) + " entries";
                return false;
            }
            p->choice_kinds.resize(k);
            p->choice_ids.resize(k);
            for (size_t i = 0; i < k; ++i) {
                p->choice_kinds[i] = r.u32();
                p->choice_ids[i] = r.u16();
            }
            r.bytes(p->choice_tail, sizeof p->choice_tail);
            p->value = r.u32();
            break;
        }
        case PresentType::Close: p->mode = r.u8(); break;
        case PresentType::Cue: p->value = r.u32(); break;
        case PresentType::End: p->why = r.str(); break;
        case PresentType::Queued:
            p->value = r.u32();
            p->why = r.str();
            break;
        default:
            *why = "unknown present type " + std::to_string(t);
            return false;
    }
    return finish(r, "a present", why);
}

std::vector<uint8_t> encode(const Answer& a) {
    Writer w;
    w.u32(a.talk).u32(a.seq).u8(static_cast<uint8_t>(a.type)).u8(a.index).u16(a.text_id).str(a.text);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Answer* a, std::string* why) {
    Reader r(body, n);
    a->talk = r.u32();
    a->seq = r.u32();
    const uint8_t t = r.u8();
    a->type = static_cast<AnswerType>(t);
    a->index = r.u8();
    a->text_id = r.u16();
    a->text = r.str();
    if (r.ok && (t < 1 || t > 3)) {
        *why = "unknown answer type " + std::to_string(t);
        return false;
    }
    return finish(r, "an answer", why);
}

}  // namespace nxrt::games::pkp::world::proto
