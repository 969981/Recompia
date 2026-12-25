// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the shared state in comparable groups (pkp_world_state_units.h).
#include "world/shared/pkp_world_state_units.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_domains.h"
#include "world/shared/pkp_world_drops.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::state_units {
namespace {

namespace L = layout;

constexpr DomainInfo kInfo[kDomains] = {
    {},
    {"saved progress and stage records", 1, false, nullptr},
    {"world cells", 3, false, nullptr},
    {"placed parts", 9, true, nullptr},
    {"ground items", 13, true, nullptr},
    {"NPC roster", 4, true, nullptr},
    {"own bag", 9, true, nullptr},
    {"own money", 4, false, nullptr},
    {"friendship and daily requests as a visitor's game reads them", 1, false, nullptr},
    {"NPC actor numbers", 6, true, nullptr},
};

void put32(std::vector<uint8_t>* out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out->push_back(static_cast<uint8_t>(v >> (8 * i)));
}
uint32_t get32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

std::string hex(const uint8_t* p, size_t n) {
    std::string s;
    char t[4];
    for (size_t i = 0; i < n && i < 48; ++i) {
        std::snprintf(t, sizeof t, "%02x", p[i]);
        s += t;
    }
    return n > 48 ? s + ".." : s;
}

const L::SharedRegion* region_of(uint32_t at) {
    for (const L::SharedRegion& r : L::kSharedRegions)
        if (at >= r.from && at < r.to) return &r;
    return nullptr;
}

const L::HostCopy* copy_of(uint32_t at) {
    for (const L::HostCopy& h : L::kHostCopies)
        if (at >= h.from && at < h.to) return &h;
    return nullptr;
}

std::string keyed_value(Domain d, const uint8_t* v, size_t n) {
    char t[96];
    switch (d) {
        case Domain::Parts:
            std::snprintf(t, sizeof t, "part %u dir %u active %u", get32(v) & 0xfff, get32(v) >> 30, v[4]);
            return t;
        case Domain::Drops:
            std::snprintf(t, sizeof t, "item 0x%x x%u serial %u", get32(v), v[4], get32(v + 5));
            return t;
        case Domain::Bag:
            std::snprintf(t, sizeof t, "item 0x%x x%u", get32(v), v[4]);
            return t;
        case Domain::Residents: return "present";
        case Domain::ResidentIds:
            std::snprintf(t, sizeof t, "actor 0x%02x%02x", v[1], v[0]);
            return t;
        default: return hex(v, n);
    }
}

std::string entry_name(Domain d, uint32_t key, uint32_t index) {
    char t[128];
    switch (d) {
        case Domain::Fields:
        case Domain::HostCopy: {
            const uint32_t at = key + index;
            if (const L::HostCopy* h = copy_of(at)) {
                std::snprintf(t, sizeof t, "%s of creature %u +0x%x", h->name, (at - h->from) / h->row, (at - h->from) % h->row);
                return t;
            }
            const char* name = domains::name_at(at);
            const L::SharedRegion* r = region_of(at);
            std::snprintf(t, sizeof t, "save+0x%x (%s)", at, name ? name : r ? r->name : "?");
            return t;
        }
        case Domain::Cells: {
            const uint32_t column = key & 0xfff;
            std::snprintf(t, sizeof t, "cell (%u,%u,%u)", (column & 63) * 32 + (index & 31), key >> 12, (column >> 6) * 32 + (index >> 5));
            return t;
        }
        case Domain::Parts:
            std::snprintf(t, sizeof t, "cell (%u,%u,%u)", index & 0xfff, index >> 12 & 0xff, index >> 20);
            return t;
        case Domain::Drops: return "net " + std::to_string(index);
        case Domain::Residents:
        case Domain::ResidentIds: return "creature " + std::to_string(index);
        case Domain::Bag: return "slot " + std::to_string(index);
        case Domain::Money: return "money";
        case Domain::kEnd: break;
    }
    return "?";
}

}  // namespace

const DomainInfo* info(uint8_t domain) { return domain && domain < kDomains ? &kInfo[domain] : nullptr; }

// The group of shared region bytes at `at`, read at save root + `from`.
static bool field_group(uint64_t base, uint32_t at, uint64_t from, uint16_t left_out, std::vector<uint8_t>* out) {
    const L::SharedRegion* r = region_of(at);
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    if (!root || !r || (at - r->from) % kFieldGroup) return false;
    const uint32_t n = std::min(kFieldGroup, r->to - at);
    out->resize(n);
    if (!guest::read(root + from, out->data(), n)) return false;
    for (uint32_t i = 0; i < n; ++i)
        (*out)[i] = (left_out >> (i / kFieldBlock) & 1) ? 0 : (*out)[i] & static_cast<uint8_t>(~domains::client_own(at + i));
    return true;
}

bool fields(uint64_t base, uint32_t at, uint16_t left_out, std::vector<uint8_t>* out) { return field_group(base, at, at, left_out, out); }

// A copy that covers only part of the group is not compared: the bytes after it are other data of the visitor's.
bool has_host_copy(uint32_t at) {
    const L::HostCopy* h = copy_of(at);
    const L::SharedRegion* r = region_of(at);
    return h && r && std::min(at + kFieldGroup, r->to) <= h->to;
}

bool host_copy(uint64_t base, uint32_t at, uint16_t left_out, std::vector<uint8_t>* out) {
    const L::HostCopy* h = copy_of(at);
    return h && field_group(base, at, h->copy + (at - h->from), left_out, out);
}

bool cell_layer(uint64_t base, uint32_t key, std::vector<uint8_t>* out) {
    const uint32_t column = key & 0xfff, y = key >> 12;
    const uint64_t a = cells::addr(cells::world(base), static_cast<int>(column & 63) * 32, static_cast<int>(y), static_cast<int>(column >> 6) * 32);
    out->resize(32 * 32 * 3);
    if (!a || !guest::read(a, out->data(), out->size())) return false;
    for (size_t i = 2; i < out->size(); i += 3) (*out)[i] &= 0xf0;   // the low bits number the part in this process's own pool
    return true;
}

bool parts(uint64_t base, uint32_t column, std::vector<uint8_t>* out) {
    std::vector<placing::Anchored> v;
    if (!placing::anchored_parts(base, static_cast<int>(column & 63), static_cast<int>(column >> 6), &v)) return false;
    std::sort(v.begin(), v.end(), [](const placing::Anchored& a, const placing::Anchored& b) { return a.cell < b.cell; });
    out->clear();
    for (const placing::Anchored& p : v) {
        put32(out, p.cell);
        put32(out, p.word);
        out->push_back(p.active);
    }
    return true;
}

bool drops(uint64_t base, std::vector<uint8_t>* out) {
    if (!drops::manager(base)) return false;
    out->clear();
    for (const drops::Ground& g : drops::list(base)) {   // in net order
        put32(out, g.net);
        put32(out, g.item);
        out->push_back(g.count);
        put32(out, g.serial);
    }
    return true;
}

bool residents(uint64_t base, bool ids, std::vector<uint8_t>* out) {
    std::map<uint32_t, uint16_t> v;
    if (!residents::present(base, &v)) return false;
    out->clear();
    for (const auto& [chara, id] : v) {
        put32(out, chara);
        if (!ids) continue;
        out->push_back(static_cast<uint8_t>(id));
        out->push_back(static_cast<uint8_t>(id >> 8));
    }
    return true;
}

void bag(const std::vector<proto::BagSlot>& slots, std::vector<uint8_t>* out) {
    out->clear();
    for (size_t i = 0; i < slots.size(); ++i) {
        if (!slots[i].count) continue;
        put32(out, static_cast<uint32_t>(i));
        put32(out, slots[i].item & 0x7fffffff);
        out->push_back(slots[i].count);
    }
}

void money(uint32_t amount, std::vector<uint8_t>* out) {
    out->clear();
    put32(out, amount);
}

uint32_t hash(const std::vector<uint8_t>& bytes) {
    uint64_t h = proto::kFnvOffset ^ bytes.size();
    size_t i = 0;
    for (; i + 8 <= bytes.size(); i += 8) {
        uint64_t w;
        std::memcpy(&w, bytes.data() + i, 8);
        h = (h ^ w) * proto::kFnvPrime;
        h ^= h >> 29;
    }
    h = proto::fnv1a_step(h, bytes.data() + i, bytes.size() - i);
    return static_cast<uint32_t>(h ^ h >> 32);
}

std::string describe(uint8_t domain, uint32_t key, const std::vector<uint8_t>& server, const std::vector<uint8_t>& client, size_t limit, size_t* n) {
    *n = 0;
    std::string out;
    const DomainInfo* d = info(domain);
    if (!d) return out;
    const Domain id = static_cast<Domain>(domain);
    const size_t stride = d->stride;
    auto line = [&](uint32_t index, const std::string& s, const std::string& c) {
        if (++*n > limit) return;
        out += (out.empty() ? "" : "; ") + entry_name(id, key, index) + ": server " + s + ", client " + c;
    };
    if (d->keyed) {
        std::map<uint32_t, std::pair<const uint8_t*, const uint8_t*>> all;
        for (size_t o = 0; o + stride <= server.size(); o += stride) all[get32(server.data() + o)].first = server.data() + o + 4;
        for (size_t o = 0; o + stride <= client.size(); o += stride) all[get32(client.data() + o)].second = client.data() + o + 4;
        for (const auto& [k, v] : all) {
            if (v.first && v.second && !std::memcmp(v.first, v.second, stride - 4)) continue;
            line(k, v.first ? keyed_value(id, v.first, stride - 4) : "nothing", v.second ? keyed_value(id, v.second, stride - 4) : "nothing");
        }
        if (id == Domain::Residents && *n)
            out += " (" + std::to_string(server.size() / stride) + " creatures on the server, " + std::to_string(client.size() / stride) + " on the client)";
        return out;
    }
    const size_t len = std::min(server.size(), client.size());
    for (size_t o = 0; o + stride <= len; o += stride) {
        size_t run = stride;
        if (!std::memcmp(server.data() + o, client.data() + o, stride)) continue;
        if (stride == 1)   // bytes: a run of differing ones is one entry
            while (run < 16 && o + run < len && server[o + run] != client[o + run]) ++run;
        const auto index = static_cast<uint32_t>(o / stride);
        if (id == Domain::Money) line(index, std::to_string(get32(server.data())), std::to_string(get32(client.data())));
        else line(index, hex(server.data() + o, run), hex(client.data() + o, run));
        o += run - stride;
    }
    if (server.size() != client.size()) line(static_cast<uint32_t>(len / stride), std::to_string(server.size()) + " bytes", std::to_string(client.size()) + " bytes");
    return out;
}

}  // namespace nxrt::games::pkp::world::state_units
