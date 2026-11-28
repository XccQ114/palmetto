// The sampled-content fallback's pure half (src/sampled_content.h, docs/frame_capture.md section 10): the row-major
// format/size decision for a fetched T#, the created-resource/pages/refuse fallback rule, the bounded cache admission
// rule and the 128x128 byte statistics the bind log prints. Synthetic bytes only; no Vulkan loader, GPU or game data.
#include "../src/sampled_content.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

using namespace palmetto::sampled_content;

int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

ImageRequest request(std::uint32_t format, std::uint32_t width, std::uint32_t height) {
    ImageRequest out{};
    out.address = 0x100001600ull;
    out.format = format;
    out.width = width;
    out.height = height;
    out.image_type = image_type_2d;
    return out;
}

}  // namespace

int main() {
    // ---- format facts: the row-major colour table and the named refusals ----
    {
        FormatFacts facts{};
        const char* why = "";
        expect(format_facts(56, facts, why), "8_8_8_8_UNORM is a row-major colour format");
        expect(facts.bytes_per_texel == 4 && facts.channels == 4, "8_8_8_8_UNORM is 4 bytes and 4 channels");
        expect(format_facts(37, facts, why), "11_11_10_UNORM is a row-major colour format");
        expect(facts.bytes_per_texel == 4 && facts.channels == 3, "11_11_10_UNORM is 4 bytes and 3 channels");
        expect(format_facts(1, facts, why) && facts.bytes_per_texel == 1 && facts.channels == 1, "R8 is 1 byte, 1 channel");
        expect(format_facts(130, facts, why) && facts.bytes_per_texel == 4 && facts.channels == 4,
               "8_8_8_8_SRGB is 4 bytes, 4 channels");
        expect(format_facts(77, facts, why) && facts.bytes_per_texel == 16 && facts.channels == 4,
               "32_32_32_32_FLOAT is 16 bytes, 4 channels");
        expect(format_facts(72, facts, why) && facts.bytes_per_texel == 12 && facts.channels == 3,
               "32_32_32 is 12 bytes, 3 channels");
        expect(format_facts(28, facts, why) && facts.bytes_per_texel == 4 && facts.channels == 2,
               "16_16_SINT (a small atlas format) is 4 bytes, 2 channels");
        why = "";
        expect(!format_facts(169, facts, why) && facts.block_compressed, "a BC1 T# is not a row-major colour format");
        expect(why && *why, "the BC1 refusal is named");
        why = "";
        expect(!format_facts(141, facts, why), "a depth/stencil T# is refused");
        why = "";
        expect(!format_facts(0, facts, why), "format 0 (invalid) is refused");
        why = "";
        expect(!format_facts(999, facts, why) && why && *why, "an unknown format is refused by name");
    }

    // ---- plan_image: the measured 4K 8_8_8_8 page, the small atlases, and every refusal ----
    {
        const Plan four_k = plan_image(request(56, 3840, 2160));
        expect(four_k.bindable, "the measured 3840x2160 8_8_8_8 T# can be built from pages");
        expect(four_k.row_bytes == 15360 && four_k.bytes == 33177600, "the 4K subresource is 15,360 B/row, 33,177,600 B");
        expect(four_k.bytes_per_texel == 4 && four_k.channels == 4, "the 4K plan is RGBA8");
        const Plan four_k_11_11_10 = plan_image(request(37, 3840, 2160));
        expect(four_k_11_11_10.bindable && four_k_11_11_10.bytes == 33177600, "the 4K 11_11_10 T# plans as 4 bytes/texel");
        const Plan atlas = plan_image(request(28, 256, 256));
        expect(atlas.bindable && atlas.row_bytes == 1024 && atlas.bytes == 262144, "the 256x256 atlas plans at 1,024 B/row");
        const Plan one = plan_image(request(28, 1, 1));
        expect(one.bindable && one.bytes == 4, "a 1x1 RGBA8 atlas texel plans at 4 B");
        const Plan r8 = plan_image(request(1, 1280, 720));
        expect(r8.bindable && r8.row_bytes == 1280 && r8.bytes == 921600, "a 1280x720 R8 T# plans at width B/row");

        ImageRequest bad = request(56, 3840, 2160);
        bad.address = 0;
        expect(!plan_image(bad).bindable, "address 0 is refused");
        bad = request(56, 3840, 2160);
        bad.address = 0x150;
        expect(!plan_image(bad).bindable, "a T# address that is not 256-byte aligned is refused");
        bad = request(56, 3840, 2160);
        bad.image_type = 10;
        expect(!plan_image(bad).bindable, "a 3D T# is refused");
        bad = request(56, 3840, 2160);
        bad.mip_count = 2;
        expect(!plan_image(bad).bindable, "a mipmapped T# is refused");
        bad = request(56, 3840, 2160);
        bad.first_mip = 1;
        expect(!plan_image(bad).bindable, "a T# whose first mip is not 0 is refused");
        bad = request(56, 3840, 2160);
        bad.layer_count = 2;
        expect(!plan_image(bad).bindable, "a multi-layer T# is refused");
        bad = request(56, 3840, 2160);
        bad.first_layer = 1;
        expect(!plan_image(bad).bindable, "a T# whose first layer is not 0 is refused");
        bad = request(56, 3840, 2160);
        bad.samples = 2;
        expect(!plan_image(bad).bindable, "a multisampled T# is refused");
        expect(!plan_image(request(56, 16385, 1)).bindable, "a width past the 14-bit field limit is refused");
        expect(!plan_image(request(56, 0, 1)).bindable, "width 0 is refused");
        expect(!plan_image(request(56, 1, 0)).bindable, "height 0 is refused");
        expect(!plan_image(request(56, 16384, 16384)).bindable, "a subresource past the 64 MiB bound is refused");
        expect(!plan_image(request(169, 256, 256)).bindable, "a block-compressed T# is refused by plan_image");
        const Plan refused = plan_image(request(169, 256, 256));
        expect(refused.why && *refused.why, "the plan refusal carries a named reason");
    }

    // ---- fallback_decision: created resource > pages > refuse ----
    {
        const Decision created = fallback_decision(true, false, request(56, 3840, 2160));
        expect(created.action == Fallback::created_resource, "a created resource takes the shim path even with no pages");
        const Decision no_pages = fallback_decision(false, false, request(56, 3840, 2160));
        expect(no_pages.action == Fallback::refuse, "no resource and no pages refuses");
        expect(no_pages.why && *no_pages.why, "the no-pages refusal is named");
        const Decision unsupported = fallback_decision(false, true, request(169, 256, 256));
        expect(unsupported.action == Fallback::refuse, "readable pages do not make an unsupported T# buildable");
        expect(unsupported.why && *unsupported.why, "the unsupported-T# refusal is named");
        const Decision build = fallback_decision(false, true, request(56, 3840, 2160));
        expect(build.action == Fallback::build_from_pages, "no resource with readable pages builds from the pages");
        expect(build.plan.bindable && build.plan.bytes == 33177600, "the build decision carries the plan");
        expect(std::strcmp(fallback_name(Fallback::build_from_pages), "build from pages") == 0, "the fallback name prints");
    }

    // ---- cache_refusal: the bounded per-address cache ----
    {
        CacheBudget budget{};
        expect(cache_refusal(0, 0, 33177600, budget) == nullptr, "the first 4K entry fits");
        expect(cache_refusal(0, 0, 0, budget) != nullptr, "an empty image is refused");
        expect(cache_refusal(8, 0, 4, budget) != nullptr, "a full entry table refuses");
        expect(cache_refusal(1, 96ull << 20, 1, budget) != nullptr, "a spent byte budget refuses");
        expect(cache_refusal(7, 64ull << 20, 33177600, budget) == nullptr, "the last 4K entry under the byte budget fits");
    }

    // ---- sample_bytes: the bounded 128x128 window statistics ----
    {
        // Two RGBA8 texels: (10,20,30,40) and black.
        const std::uint8_t pixels[8] = {10, 20, 30, 40, 0, 0, 0, 0};
        const Stats stats = sample_bytes(pixels, sizeof(pixels), 8, 2, 1, 4);
        expect(stats.total == 2 && stats.non_black == 1, "one of two texels is non-black");
        expect(stats.mean[0] == 5 && stats.mean[1] == 10 && stats.mean[2] == 15 && stats.mean[3] == 20,
               "the per-lane means are over both texels");
        expect(stats.min[0] == 0 && stats.max[0] == 10, "lane 0 spans 0..10");
        expect(stats.width == 2 && stats.height == 1, "the sampled window is the image extent");

        // The window clamps at 128 texels: a lit texel past it is not counted.
        std::vector<std::uint8_t> wide(std::size_t(200) * 4, 0);
        wide[129 * 4] = 7;
        const Stats clamped = sample_bytes(wide.data(), wide.size(), 800, 200, 1, 4);
        expect(clamped.total == 128 && clamped.non_black == 0, "the window is bounded to 128 texels and skips texel 129");
        wide[127 * 4] = 7;
        const Stats inside = sample_bytes(wide.data(), wide.size(), 800, 200, 1, 4);
        expect(inside.non_black == 1 && inside.max[0] == 7, "a lit texel inside the window is counted");

        // A row that does not fit the reported size is not counted (a short read cannot overstate the sample).
        const Stats short_read = sample_bytes(pixels, 4, 8, 2, 1, 4);
        expect(short_read.total == 0, "a truncated window is not counted");

        // An all-zero window is black.
        const std::uint8_t zero[8] = {};
        const Stats black = sample_bytes(zero, sizeof(zero), 8, 2, 1, 4);
        expect(black.total == 2 && black.non_black == 0 && black.mean[0] == 0 && black.max[3] == 0,
               "an all-zero window is black");

        // A 16-bit-per-channel texel is counted as two byte lanes.
        const std::uint8_t wide_texels[4] = {0x34, 0x12, 0, 0};
        const Stats lanes = sample_bytes(wide_texels, sizeof(wide_texels), 4, 2, 1, 2);
        expect(lanes.total == 2 && lanes.non_black == 1 && lanes.mean[0] == 0x1a && lanes.mean[1] == 9,
               "a 16-bit texel contributes its two byte lanes");
    }

    if (failures) {
        std::fprintf(stderr, "%d sampled-content check(s) failed\n", failures);
        return 1;
    }
    std::fprintf(stderr, "sampled_content: all checks passed\n");
    return 0;
}
