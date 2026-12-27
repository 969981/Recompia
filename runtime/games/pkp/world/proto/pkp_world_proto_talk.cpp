// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: talks, Present and Answer (pkp_world_proto.h, P5a).
//
// Present: u32 talk, u8 type, u8 flags, u8 causer, u8 lane, then by type: Start u16 chara; Message u32 seq, u8 mode, u16 length, the
// message bytes, texts; Choices u32 seq, u8 n, n x (u32 kind, u16 id), the tail bytes, u32 value, texts; Close u8 mode; End str why;
// Command u32 seq, u32 command, u32 track, u32 argc, u16 n + n bytes of args, u16 n + n bytes of the runner; Line u32 value. Texts: u8 n,
// n x (str raw, str expanded). Answer: u32 talk, u32 seq, u8 type, u8 index, u16 text id, str text; CommandDone adds u16 n patches
// (u16 at, u16 k, k bytes), u8 n fields (u32 at, u8 size, u32 value), u8 window up, the bag and the storage (each u8 n, n x (u32 item, u8
// count)).
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {
namespace {

bool finish(const Reader& r, const char* what, std::string* why) {
    if (r.done()) return true;
    *why = std::string(what) + (r.ok ? " has bytes after its end" : " is cut short");
    return false;
}

std::string cut(const std::string& s) { return s.size() <= kTextMax ? s : s.substr(0, kTextMax); }

void put_texts(Writer& w, const std::vector<TextPair>& t) {
    const size_t k = t.size() < 8 ? t.size() : 8;
    w.u8(static_cast<uint8_t>(k));
    for (size_t i = 0; i < k; ++i) w.str(cut(t[i].raw)).str(cut(t[i].expanded));
}

void get_texts(Reader& r, std::vector<TextPair>* t) {
    const size_t k = r.u8();
    t->resize(k);
    for (size_t i = 0; i < k && r.ok; ++i) {
        (*t)[i].raw = r.str();
        (*t)[i].expanded = r.str();
    }
}

void put_arg_strs(Writer& w, const std::vector<std::string>& v) {
    const size_t k = v.size() < kMessageArgCount ? v.size() : kMessageArgCount;
    w.u8(static_cast<uint8_t>(k));
    for (size_t i = 0; i < k; ++i) w.str(cut(v[i]));
}

bool get_arg_strs(Reader& r, std::vector<std::string>* v) {
    const size_t k = r.u8();
    if (k > kMessageArgCount) return false;
    v->resize(k);
    for (size_t i = 0; i < k && r.ok; ++i) (*v)[i] = r.str();
    return r.ok;
}

void put_blob(Writer& w, const std::vector<uint8_t>& b) {
    const size_t k = b.size() < 0xffff ? b.size() : 0xffff;
    w.u16(static_cast<uint16_t>(k)).bytes(b.data(), k);
}

bool get_blob(Reader& r, std::vector<uint8_t>* b, size_t max) {
    const size_t k = r.u16();
    if (k > max || !r.need(k)) return false;
    b->resize(k);
    r.bytes(b->data(), k);
    return true;
}

void put_slots(Writer& w, const std::vector<BagSlot>& v) {
    const size_t n = v.size() < 0xff ? v.size() : 0xff;
    w.u8(static_cast<uint8_t>(n));
    for (size_t i = 0; i < n; ++i) w.u32(v[i].item).u8(v[i].count);
}

void get_slots(Reader& r, std::vector<BagSlot>* v) {
    v->resize(r.u8());
    for (BagSlot& s : *v) {
        s.item = r.u32();
        s.count = r.u8();
    }
}

}  // namespace

const char* present_name(PresentType t) {
    switch (t) {
        case PresentType::Start: return "start";
        case PresentType::Message: return "message";
        case PresentType::Choices: return "choices";
        case PresentType::Close: return "close";
        case PresentType::End: return "end";
        case PresentType::Command: return "command";
        case PresentType::Line: return "line";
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
            w.u32(p.seq).u8(p.mode).u8(p.lang).u16(static_cast<uint16_t>(k)).bytes(p.msg.data(), k);
            put_arg_strs(w, p.msg_arg_strs);
            put_blob(w, p.image);
            put_texts(w, p.texts);
            break;
        }
        case PresentType::Choices: {
            const size_t k = p.choice_ids.size() < kChoiceMax ? p.choice_ids.size() : kChoiceMax;
            w.u32(p.seq).u8(p.lang).u8(static_cast<uint8_t>(k));
            for (size_t i = 0; i < k; ++i) {
                w.u32(i < p.choice_kinds.size() ? p.choice_kinds[i] : 0).u16(p.choice_ids[i]);
                static const std::vector<uint8_t> kEmptyBlob;
                static const std::vector<std::string> kEmptyStrs;
                put_blob(w, i < p.choice_refs.size() ? p.choice_refs[i] : kEmptyBlob);
                put_arg_strs(w, i < p.choice_arg_strs.size() ? p.choice_arg_strs[i] : kEmptyStrs);
            }
            w.bytes(p.choice_tail, sizeof p.choice_tail).u32(p.value);
            put_blob(w, p.image);
            put_texts(w, p.texts);
            break;
        }
        case PresentType::Close: w.u8(p.mode); break;
        case PresentType::End: w.str(p.why).u32(p.value).u16(p.search); break;
        case PresentType::Command:
            w.u32(p.seq).u32(p.command).u32(p.track).u32(p.argc);
            put_blob(w, p.args);
            put_blob(w, p.image);
            break;
        case PresentType::Line: w.u32(p.value); break;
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
            p->lang = r.u8();
            const size_t k = r.u16();
            if (k > kMessageBytes || !r.need(k)) {
                *why = "a message present of " + std::to_string(k) + " bytes";
                return false;
            }
            p->msg.resize(k);
            r.bytes(p->msg.data(), k);
            if (!get_arg_strs(r, &p->msg_arg_strs) || !get_blob(r, &p->image, kRunnerRegsImage)) {
                *why = "a message present with bad arg strings or runner regs";
                return false;
            }
            get_texts(r, &p->texts);
            break;
        }
        case PresentType::Choices: {
            p->seq = r.u32();
            p->lang = r.u8();
            const size_t k = r.u8();
            if (k > kChoiceMax) {
                *why = "a choices present of " + std::to_string(k) + " entries";
                return false;
            }
            p->choice_kinds.resize(k);
            p->choice_ids.resize(k);
            p->choice_refs.resize(k);
            p->choice_arg_strs.resize(k);
            for (size_t i = 0; i < k; ++i) {
                p->choice_kinds[i] = r.u32();
                p->choice_ids[i] = r.u16();
                if (!get_blob(r, &p->choice_refs[i], kTextRefBytes) || !get_arg_strs(r, &p->choice_arg_strs[i])) {
                    *why = "a choices present with bad text ref or arg strings";
                    return false;
                }
            }
            r.bytes(p->choice_tail, sizeof p->choice_tail);
            p->value = r.u32();
            if (!get_blob(r, &p->image, kRunnerRegsImage)) {
                *why = "a choices present with bad runner regs";
                return false;
            }
            get_texts(r, &p->texts);
            break;
        }
        case PresentType::Close: p->mode = r.u8(); break;
        case PresentType::End:
            p->why = r.str();
            p->value = r.u32();
            p->search = r.u16();
            break;
        case PresentType::Command:
            p->seq = r.u32();
            p->command = r.u32();
            p->track = r.u32();
            p->argc = r.u32();
            if (!get_blob(r, &p->args, kCommandArgsMax * 8) || !get_blob(r, &p->image, kRunnerImage)) {
                *why = "a command present with arguments or a runner too long or cut short";
                return false;
            }
            break;
        case PresentType::Line: p->value = r.u32(); break;
        default:
            *why = "unknown present type " + std::to_string(t);
            return false;
    }
    return finish(r, "a present", why);
}

std::vector<uint8_t> encode(const Answer& a) {
    Writer w;
    w.u32(a.talk).u32(a.seq).u8(static_cast<uint8_t>(a.type)).u8(a.index).u16(a.text_id).str(a.text);
    if (a.type == AnswerType::CommandDone) {
        const size_t np = a.patches.size() < kPatchMax ? a.patches.size() : kPatchMax;
        w.u16(static_cast<uint16_t>(np));
        for (size_t i = 0; i < np; ++i) {
            w.u16(a.patches[i].at);
            put_blob(w, a.patches[i].bytes);
        }
        const size_t nf = a.fields.size() < kFieldMax ? a.fields.size() : kFieldMax;
        w.u8(static_cast<uint8_t>(nf));
        for (size_t i = 0; i < nf; ++i) w.u32(a.fields[i].at).u8(a.fields[i].size).u32(a.fields[i].value);
        w.u8(a.window_up);
        put_slots(w, a.bag);
        put_slots(w, a.storage);
        if (a.text_id == kPicksPhoto) {
            w.u16(a.photo_number);
            put_blob(w, a.photo_row);
        }
    }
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
    if (r.ok && (t < 1 || t > 5)) {
        *why = "unknown answer type " + std::to_string(t);
        return false;
    }
    if (r.ok && a->type == AnswerType::CommandDone) {
        const size_t np = r.u16();
        if (np > kPatchMax) {
            *why = "a command answer with " + std::to_string(np) + " runner patches";
            return false;
        }
        a->patches.resize(np);
        for (RunnerPatch& p : a->patches) {
            p.at = r.u16();
            if (!get_blob(r, &p.bytes, kRunnerImage) || p.at + p.bytes.size() > kRunnerImage) {
                *why = "a command answer with a patch outside the runner";
                return false;
            }
        }
        const size_t nf = r.u8();
        if (nf > kFieldMax) {
            *why = "a command answer with " + std::to_string(nf) + " body fields";
            return false;
        }
        a->fields.resize(nf);
        for (BodyField& f : a->fields) {
            f.at = r.u32();
            f.size = r.u8();
            f.value = r.u32();
        }
        a->window_up = r.u8();
        get_slots(r, &a->bag);
        get_slots(r, &a->storage);
        if (r.ok && ((!a->bag.empty() && a->bag.size() != kBagSlots) || a->storage.size() > kStoragePlacesMax)) {
            *why = "a command answer with " + std::to_string(a->bag.size()) + " bag and " + std::to_string(a->storage.size()) + " storage places";
            return false;
        }
        if (r.ok && a->text_id == kPicksPhoto) {
            a->photo_number = r.u16();
            if (!get_blob(r, &a->photo_row, kPhotoRowBytes) ||
                (!a->photo_row.empty() && (a->photo_row.size() != kPhotoRowBytes || a->photo_number > kPhotoMaxNumber))) {
                *why = "a photo picker answer with invalid photo " + std::to_string(a->photo_number) + " (" +
                       std::to_string(a->photo_row.size()) + " bytes)";
                return false;
            }
        }
    }
    return finish(r, "an answer", why);
}

}  // namespace nxrt::games::pkp::world::proto
