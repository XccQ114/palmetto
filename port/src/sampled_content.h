#pragma once

// The sampled-content fallback's pure half (docs/frame_capture.md section 10, PALMETTO_SAMPLED_CONTENT).
//
// The compose pass's pixel shader fetches its sampled T# descriptors itself out of the published matrix block instead
// of reading them from a descriptor table. A T# whose console address has a title-placed resource is bound by the
// shim's existing binder; this header decides whether the other case can be served by building a committed layer image
// from the title's own linear, row-major pages at that address (the GPU-view pair's CPU reservation, an arena
// stand-in, or committed title memory).
//
// Everything here is pure: no Vulkan call, no OS call, no allocation. The device half (d3d12_vulkan_device.cpp)
// reads the pages and creates the image; the replay half (vulkan_replay.h) prints the bounded per-draw report. Both
// call these functions, and port/test/sampled_content_test.cpp pins the truth tables with no GPU.
//
// Scope, measured on the title's compose draw: mip 0, layer 0, one sample, image_2d only, and only formats whose
// texels are packed row-major (the measured 4K 3840x2160 8_8_8_8_UNORM page at `format 56`, and the small atlas
// formats). A block-compressed, depth/stencil, multi-layer, mipmapped, multisampled or non-2D T# is refused by name:
// the console's linear subresource order for those shapes is not measured, and guessing it would upload a wrong image.

#include <algorithm>
#include <cstdint>

namespace palmetto::sampled_content {

// The largest source the fallback will read and upload for one address: a full 4K RGBA8 subresource is 33,177,600 B,
// so two fit; the bound exists so a malformed T# cannot ask for an unbounded read.
inline constexpr std::uint64_t max_source_bytes = std::uint64_t(64) << 20;
// GFX10 WIDTH/HEIGHT fields are 14 bits each: a decoded T# cannot name more than this.
inline constexpr std::uint32_t max_extent = 16384;
// GFX10 ImageType::image_2d. The helper is deliberately free of the Vulkan-headers dependency gfx10_descriptors.h
// has, so a GPU-free test links only this file.
inline constexpr std::uint32_t image_type_2d = 9;
// The statistics window the logs print: the top-left 128x128 texels, bounded again by the image extent.
inline constexpr std::uint32_t sample_window = 128;

// What one GFX10_FORMAT code says about a row-major texel. `bytes_per_texel` is the packed texel size, `channels` the
// number of colour channels it names (4 for formats with an alpha field, 3 for 11_11_10 and friends), and `name` the
// GFX10_FORMAT_* suffix the logs print. Block-compressed codes are reported with `block_compressed` set so a caller can
// refuse them by name instead of by absence.
struct FormatFacts {
    std::uint32_t bytes_per_texel = 0;
    std::uint32_t channels = 0;
    bool block_compressed = false;
    const char* name = "";
};

// The row-major colour formats this port can build a linear layer image from. False when the code is not one of them;
// `why` then names the family (a block-compressed, depth/stencil, fmask or media format). The list covers the formats
// the measured title produces: 8_8_8_8_UNORM (56) for the fetched 4K T#, its sRGB/UINT siblings, the 16-bit families,
// the 10_11_11/11_11_10 packings, the small R8/RG8/R32/RG32/RGBA32 atlas formats and the 4_4_4_4 / 5_6_5 packings.
inline bool format_facts(std::uint32_t gfx10_format, FormatFacts& out, const char*& why) {
    out = {};
    why = "";
    switch (gfx10_format) {
    case 1: case 2: case 3: case 4: case 5: case 6:
        out = {1, 1, false, "8"};
        return true;
    case 7: case 8: case 9: case 10: case 11: case 12: case 13:
        out = {2, 1, false, "16"};
        return true;
    case 14: case 15: case 16: case 17: case 18: case 19:
        out = {2, 2, false, "8_8"};
        return true;
    case 20: case 21: case 22:
        out = {4, 1, false, "32"};
        return true;
    case 23: case 24: case 25: case 26: case 27: case 28: case 29:
        out = {4, 2, false, "16_16"};
        return true;
    case 30: case 31: case 32: case 33: case 34: case 35: case 36:
        out = {4, 3, false, "10_11_11"};
        return true;
    case 37: case 38: case 39: case 40: case 41: case 42: case 43:
        out = {4, 3, false, "11_11_10"};
        return true;
    case 44: case 45: case 46: case 47: case 48: case 49:
        out = {4, 4, false, "10_10_10_2"};
        return true;
    case 50: case 51: case 52: case 53: case 54: case 55:
        out = {4, 4, false, "2_10_10_10"};
        return true;
    case 56: case 57: case 58: case 59: case 60: case 61:
        out = {4, 4, false, "8_8_8_8"};
        return true;
    case 62: case 63: case 64:
        out = {8, 2, false, "32_32"};
        return true;
    case 65: case 66: case 67: case 68: case 69: case 70: case 71:
        out = {8, 4, false, "16_16_16_16"};
        return true;
    case 72: case 73: case 74:
        out = {12, 3, false, "32_32_32"};
        return true;
    case 75: case 76: case 77:
        out = {16, 4, false, "32_32_32_32"};
        return true;
    case 128:
        out = {1, 1, false, "8_SRGB"};
        return true;
    case 129:
        out = {2, 2, false, "8_8_SRGB"};
        return true;
    case 130:
        out = {4, 4, false, "8_8_8_8_SRGB"};
        return true;
    case 132:
        out = {4, 3, false, "5_9_9_9_FLOAT"};
        return true;
    case 133:
        out = {2, 3, false, "5_6_5"};
        return true;
    case 134: case 135:
        out = {2, 4, false, "5_5_5_1"};
        return true;
    case 136:
        out = {2, 4, false, "4_4_4_4"};
        return true;
    case 137:
        out = {2, 2, false, "4_4"};
        return true;
    default:
        break;
    }
    // Name the family a refusal belongs to, so the boot log says why a fetched T# was not built.
    if (gfx10_format >= 169 && gfx10_format <= 182) {
        out = {0, 0, true, "BC compressed"};
        why = "a block-compressed T#: its pages are not row-major texels";
        return false;
    }
    if ((gfx10_format >= 141 && gfx10_format <= 146) || (gfx10_format >= 156 && gfx10_format <= 168)) {
        why = "a depth/stencil or fmask T#: its planes are not a sampled colour layout";
        return false;
    }
    if (gfx10_format >= 265) {
        why = "a media/YCbCr/planar T#: its layout is not the console's row-major subresource order";
        return false;
    }
    why = "a GFX10 format code that is not in the row-major colour table";
    return false;
}

// One decoded T# the fallback is asked to serve (gfx10::Image's fields, without the Vulkan-headers dependency).
struct ImageRequest {
    std::uint64_t address = 0;       // the console VA the T# names (gfx10::Image::address)
    std::uint32_t format = 0;        // GFX10_FORMAT_* code
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t image_type = 0;    // gfx10::ImageType as a number (9 = 2D)
    std::uint32_t first_mip = 0;
    std::uint32_t mip_count = 1;
    std::uint32_t first_layer = 0;
    std::uint32_t layer_count = 1;
    std::uint32_t samples = 1;
};

// What building a layer image for one T# costs. `row_bytes` is the packed width (the host-image-copy source pitch);
// `bytes` is row_bytes * height. `why` is the named refusal when `bindable` is false.
struct Plan {
    bool bindable = false;
    std::uint32_t bytes_per_texel = 0;
    std::uint32_t channels = 0;
    std::uint64_t row_bytes = 0;
    std::uint64_t bytes = 0;
    const char* why = "";
};

// The fallback's format/size decision. Pure; the device calls it before reading a byte and the test pins every refusal.
inline Plan plan_image(const ImageRequest& request) {
    Plan plan{};
    if (!request.address) { plan.why = "the T# names address 0"; return plan; }
    if (request.address % 256) { plan.why = "the T# address is not 256-byte aligned (the T# keeps 48 bits of a 256-unit address)"; return plan; }
    if (request.image_type != image_type_2d) { plan.why = "only a 2D T# is built from a linear subresource"; return plan; }
    if (request.first_mip != 0 || request.mip_count != 1) { plan.why = "only mip 0 is built: the title's linear subresource order above it is not measured"; return plan; }
    if (request.first_layer != 0 || request.layer_count != 1) { plan.why = "only a single-layer T# is built: the measured pages hold one subresource"; return plan; }
    if (request.samples != 1) { plan.why = "a multisampled T# has no linear row-major page layout"; return plan; }
    FormatFacts facts{};
    const char* why = "";
    if (!format_facts(request.format, facts, why)) { plan.why = why; return plan; }
    if (!request.width || !request.height || request.width > max_extent || request.height > max_extent) {
        plan.why = "the T# extent is 0 or past the 16384 field limit";
        return plan;
    }
    const std::uint64_t row_bytes = std::uint64_t(request.width) * facts.bytes_per_texel;
    const std::uint64_t bytes = row_bytes * request.height;
    if (row_bytes > max_source_bytes || bytes > max_source_bytes || bytes / request.height != row_bytes) {
        plan.why = "the row-major subresource is larger than the 64 MiB fallback bound";
        return plan;
    }
    plan.bindable = true;
    plan.bytes_per_texel = facts.bytes_per_texel;
    plan.channels = facts.channels;
    plan.row_bytes = row_bytes;
    plan.bytes = bytes;
    return plan;
}

// What the binder should do for one fetched T# (docs/frame_capture.md section 10).
enum class Fallback : std::uint8_t {
    created_resource = 0,  // a title-placed D3D12 resource exists: the shim binds it, no page read
    build_from_pages = 1,  // no resource, and the title's pages are host-readable: build and bind a layer image
    refuse = 2,            // no resource and no usable pages (or an unsupported T# shape): keep the null binding
};

inline const char* fallback_name(Fallback action) {
    switch (action) {
    case Fallback::created_resource: return "created resource";
    case Fallback::build_from_pages: return "build from pages";
    case Fallback::refuse: return "refuse";
    }
    return "unknown";
}

struct Decision {
    Fallback action = Fallback::refuse;
    const char* why = "";
    Plan plan{};
};

// The fallback decision for one fetched T#: a created resource wins (the shim owns it); otherwise the pages must be
// host-readable and the T# must plan; otherwise the refusal is named. Pure; the boot log and the tests both read it.
inline Decision fallback_decision(bool created_resource, bool pages_readable, const ImageRequest& request) {
    Decision decision{};
    if (created_resource) {
        decision.action = Fallback::created_resource;
        decision.why = "the T# names a title-placed resource";
        return decision;
    }
    if (!pages_readable) {
        decision.action = Fallback::refuse;
        decision.why = "no created resource and the title pages at the T# address are not host-readable";
        return decision;
    }
    decision.plan = plan_image(request);
    if (!decision.plan.bindable) {
        decision.action = Fallback::refuse;
        decision.why = decision.plan.why;
        return decision;
    }
    decision.action = Fallback::build_from_pages;
    decision.why = "";
    return decision;
}

// The bounded per-address cache the device keeps of built images (bounded so a malformed block cannot make the boot
// allocate without limit). `cache_refusal` is the pure admission rule: null when a new entry of `added` bytes fits.
struct CacheBudget {
    std::uint32_t max_entries = 8;
    std::uint64_t max_bytes = std::uint64_t(96) << 20;
};

inline const char* cache_refusal(std::uint32_t entries, std::uint64_t bytes, std::uint64_t added, const CacheBudget& budget) {
    if (!added) return "the built image has no bytes";
    if (entries >= budget.max_entries) return "the sampled-content cache is full (8 addresses); this T# keeps the null binding";
    if (added > budget.max_bytes || bytes > budget.max_bytes - added)
        return "the sampled-content cache byte budget is spent (96 MiB); this T# keeps the null binding";
    return nullptr;
}

// The bounded statistics of the bytes a bind uploaded: the top-left `sample_window` x `sample_window` texels, per byte
// lane. A lane is one byte of the packed texel (its channel for 8-bit formats, its low byte for wider ones); the first
// four lanes are counted, and `non_black` counts texels whose every byte is non-zero. Unreadable (truncated) rows are
// not counted, so `total` says how much of the window the sample covers.
struct Stats {
    std::uint64_t mean[4]{};
    std::uint32_t min[4]{};
    std::uint32_t max[4]{};
    std::uint64_t non_black = 0;
    std::uint64_t total = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

inline Stats sample_bytes(const std::uint8_t* bytes, std::uint64_t size, std::uint64_t row_bytes, std::uint32_t width,
                          std::uint32_t height, std::uint32_t bytes_per_texel) {
    Stats stats{};
    if (!bytes || !size || !row_bytes || !bytes_per_texel) return stats;
    stats.width = std::min(width, sample_window);
    stats.height = std::min(height, sample_window);
    const std::uint32_t lanes = std::min(bytes_per_texel, 4u);
    std::uint64_t sum[4]{};
    std::uint32_t low[4] = {255, 255, 255, 255};
    std::uint32_t high[4]{};
    for (std::uint32_t y = 0; y < stats.height; ++y) {
        const std::uint64_t row = std::uint64_t(y) * row_bytes;
        if (row >= size || row + std::uint64_t(stats.width) * bytes_per_texel > size) break;
        for (std::uint32_t x = 0; x < stats.width; ++x) {
            const std::uint8_t* texel = bytes + row + std::uint64_t(x) * bytes_per_texel;
            bool lit = false;
            for (std::uint32_t lane = 0; lane < bytes_per_texel; ++lane) {
                const std::uint32_t value = texel[lane];
                if (value) lit = true;
                if (lane >= lanes) continue;
                sum[lane] += value;
                low[lane] = std::min(low[lane], value);
                high[lane] = std::max(high[lane], value);
            }
            if (lit) ++stats.non_black;
            ++stats.total;
        }
    }
    for (std::uint32_t lane = 0; lane < 4; ++lane) {
        stats.mean[lane] = stats.total ? sum[lane] / stats.total : 0;
        stats.min[lane] = stats.total ? low[lane] : 0;
        stats.max[lane] = stats.total ? high[lane] : 0;
    }
    return stats;
}

}  // namespace palmetto::sampled_content
