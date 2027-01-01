// SPDX-License-Identifier: GPL-3.0-or-later
// The one way to ask for a screenshot of the next presented picture, for the code that has no renderer to call: the test tooling (@shot) and
// the mods host. The graphics layer (play mode) registers the provider that owns the renderer; with none registered a request fails.
// "bare" leaves the runtime's own menus out of that one capture (the F1 menu, the on-screen keyboard, the quit prompt, the touch button and
// the notices); a request that is not bare keeps whatever the overlay draws for a screenshot today. Any thread.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

namespace nxrt::screenshot {

// Writes the next presented frame as a PNG at png_path (absolute; its folder exists) and returns once it is requested, not once the file
// exists. false: the capture could not be requested.
using ProviderFn = bool (*)(const char* png_path, bool bare, void* user);
void set_provider(ProviderFn fn, void* user);   // fn null: take it out

bool request(const char* png_path, bool bare);   // false: no provider, or it failed

// The next presented frame's pixels for the caller to keep (a photo of the game), always bare. Each is called at most
// once after photo() returned true, and never when no frame ends any more (the window or the device is gone): `taken` on the rendering thread once the frame has been read back (or was given up), so what was changed for that frame can
// be put back; then `picture` on a worker thread with tightly packed RGBA8 rows (sRGB; an HDR frame clipped at paper white), empty when
// the frame could not be read.
struct Photo {
    std::function<void()> taken;
    std::function<void(std::vector<uint8_t>&& rgba, uint32_t width, uint32_t height)> picture;
};
using PhotoProviderFn = bool (*)(Photo&& photo);
void set_photo_provider(PhotoProviderFn fn);     // null: take it out
bool photo(Photo&& photo);                       // false: no provider, or another capture is pending; nothing is called

}  // namespace nxrt::screenshot
