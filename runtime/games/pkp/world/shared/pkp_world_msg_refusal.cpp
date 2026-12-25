// SPDX-License-Identifier: GPL-3.0-or-later
// Native refusals of the game's own requests (pkp_world_msg_refusal.h).
#include "world/shared/pkp_world_msg_refusal.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_net_codec.h"

namespace nxrt::games::pkp::world::msg_refusal {
namespace {

const layout::NetRefusal* row_of(uint32_t type) {
    for (const auto& r : layout::kNetRefusals)
        if (r.request == type) return &r;
    return nullptr;
}

}  // namespace

Result build(::Ctx* c, uint64_t base, uint32_t type, uint64_t msg, Reply* out, std::string* why) {
    const layout::NetRefusal* row = row_of(type);
    if (!row) return Result::NotWaited;
    if (row->quiet_off && (guest::rd<uint8_t>(msg + row->quiet_off) != 0) == row->quiet_when_set) return Result::NotWaited;
    const net_codec::Message reply(c, base, row->reply);
    if (!reply) {
        *why = "the reply type is not in the game's registry";
        return Result::Failed;
    }
    for (const auto& f : row->fields)
        if (f.size) std::memcpy(reinterpret_cast<void*>(reply.ptr() + f.to), reinterpret_cast<const void*>(msg + f.from), f.size);
    guest::wr<uint8_t>(reply.ptr() + row->accepted, row->no);
    out->type = row->reply;
    return net_codec::serialize(c, base, reply.ptr(), &out->payload, why) ? Result::Built : Result::Failed;
}

Result build(::Ctx* c, uint64_t base, uint32_t type, const std::vector<uint8_t>& payload, Reply* out, std::string* why) {
    if (!row_of(type)) return Result::NotWaited;
    const net_codec::Message msg(c, base, type);
    if (!msg) {
        *why = "the type is not in the game's registry";
        return Result::Failed;
    }
    // The reader may say the object does not stand in this world; the fields are filled all the same, and a refusal only echoes them.
    if (!net_codec::read_fields(c, base, type, msg.ptr(), payload, why)) return Result::Failed;
    return build(c, base, type, msg.ptr(), out, why);
}

void check(::Ctx* c, uint64_t base, const char* side) {
    int good = 0, bad = 0;
    for (const auto& r : layout::kNetRefusals) {
        std::string why;
        Reply reply;
        const net_codec::Message msg(c, base, r.request), back(c, base, r.reply);
        bool ok = msg && back;
        if (ok && r.quiet_off) guest::wr<uint8_t>(msg.ptr() + r.quiet_off, r.quiet_when_set ? 0 : 1);
        ok = ok && build(c, base, r.request, msg.ptr(), &reply, &why) == Result::Built &&
             net_codec::read_fields(c, base, r.reply, back.ptr(), reply.payload, &why) &&
             guest::rd<uint8_t>(back.ptr() + r.accepted) == r.no;
        ok ? ++good : ++bad;
        if (!ok) NXLOG_W(proto::kTag, "%s tunnel: the refusal of %s cannot be built: %s", side, net_codec::type_name(r.request), why.c_str());
    }
    NXLOG_I(proto::kTag, "%s tunnel: native refusals: %d good, %d failed", side, good, bad);
}

}  // namespace nxrt::games::pkp::world::msg_refusal
