// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <cstdint>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::server::why {

// Producers on the story thread. Console, zip worker and test bridge read published strings only.
bool open(uint16_t word);
void install(uint64_t base);
void reset();
void unload();
void words(const std::vector<uint16_t>& qs);
void begin_sample();
void timed(unsigned id);
void gate(unsigned id, bool start, bool told, bool met, uint64_t out);
void sample(::Ctx* c, uint64_t gm);
void asked(unsigned slot, bool yes);
void received(unsigned kind, unsigned slot, unsigned seq, unsigned arg);
void native(uint64_t scheduler, uint64_t list);
std::vector<std::string> lines(const std::string& arg);
bool json(unsigned id, std::string* out);

}  // namespace nxrt::games::pkp::world::server::why
