#pragma once

// The 64-byte view record Xbox device slot 70 takes for a texture-shaped publication, and the pure rules this port
// applies to it (docs/device_slot70.md section 14). One field is measured on this title: the console GPU address of
// the texture's texels at +0x28 (the non-zero dword count of the 64 bytes it names equals the extent's texel payload:
// 6 and 12 dwords for 6- and 12-slice 1x1 textures). The bytes before it are a desktop D3D12_SHADER_RESOURCE_VIEW_DESC
// in the peer evidence; this title has only dumped that shape for buffer records, so the decoder reads those fields for
// the probe and nothing here depends on them: the gates use the resource description the other argument carries, as the
// measured pair path already does.
//
// No game data is here: offsets, format numbers, bounds and refusal reasons only.

#include <d3d12.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace palmetto::slot70view {

inline constexpr std::size_t kRecordBytes = 0x40;
inline constexpr std::size_t kDesktopViewBytes = 0x28;
inline constexpr std::size_t kFormatOffset = 0x00;
inline constexpr std::size_t kDimensionOffset = 0x04;
inline constexpr std::size_t kMappingOffset = 0x08;
inline constexpr std::size_t kAddressOffset = 0x28;
inline constexpr std::size_t kFlagOffset = 0x3C;
inline constexpr std::uint64_t kAddressLimit = std::uint64_t{1} << 48;

// Bounds: one measured boot publishes 60 texture records whose subresource 0 totals about 3.76 MiB (the largest single
// one 3,686,400 B). The per-texture bound is the switch's (PALMETTO_SLOT70_TEXVIEW_MAX, default 64 MiB); the created
// count and their total are the port's own memory guard.
inline constexpr std::uint64_t kDefaultMaxBytes = std::uint64_t{64} << 20;
inline constexpr std::uint64_t kMaxTotalBytes = std::uint64_t{256} << 20;
inline constexpr unsigned kMaxTextures = 256;
inline constexpr std::uint64_t kMaxDimension = 16384;
inline constexpr std::uint64_t kMaxVolumeDepth = 8192;
inline constexpr std::uint64_t kMaxLayers = 8191;
inline constexpr UINT16 kMaxMipLevels = 15;

// D3D12_RESOURCE_FLAG bits that make a texture GPU-written (the peer's read-only rule): a render target, depth-stencil,
// unordered-access or shader-resource-denied texture is not memory to read.
inline constexpr UINT kGpuWrittenFlags = UINT(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) |
                                         UINT(D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) |
                                         UINT(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) |
                                         UINT(D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);

struct AddressView {
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;                     // record +0x00: the desktop view's format (logged)
    D3D12_SRV_DIMENSION dimension = D3D12_SRV_DIMENSION_UNKNOWN;  // record +0x04 (logged)
    UINT mapping = 0;                                             // record +0x08: Shader4ComponentMapping
    std::uint64_t address = 0;                                    // record +0x28: the texture memory (the field used)
    std::int32_t flag = 0;                                        // record +0x3C (logged)
};

// The measured half of the record: a readable 0x40 bytes, a non-zero 48-bit address at +0x28, and the always-set bit
// of D3D12's Shader4ComponentMapping (0x1688 is the default). A short or absent record is refused.
inline bool decode_address_view(const void* record, std::size_t bytes, AddressView& out) {
    if (!record || bytes < kRecordBytes) return false;
    const auto* raw = static_cast<const std::uint8_t*>(record);
    AddressView view{};
    std::memcpy(&view.format, raw + kFormatOffset, sizeof(view.format));
    std::memcpy(&view.dimension, raw + kDimensionOffset, sizeof(view.dimension));
    std::memcpy(&view.mapping, raw + kMappingOffset, sizeof(view.mapping));
    std::memcpy(&view.address, raw + kAddressOffset, sizeof(view.address));
    std::memcpy(&view.flag, raw + kFlagOffset, sizeof(view.flag));
    if (!view.address || view.address >= kAddressLimit) return false;
    if ((view.mapping >> 12) != 1) return false;
    out = view;
    return true;
}

// Why a texture-shaped record is not turned into a T#. The runtime adds the reasons only it can decide (a texture
// that could not be read, made or filled, and the creation-shape and budget refusals).
enum class Refusal : std::uint8_t {
    none = 0,
    record_unreadable,
    address_missing,
    mapping_invalid,
    dimension_unsupported,
    format_unsupported,
    layout_not_linear,
    samples_unsupported,
    flags_gpu_written,
    extent_unsupported,
    payload_over_cap,
    destination_unwritable,
    address_unreadable,
    count_size_mismatch,
    creation_shape_mismatch,
    create_refused,
    fill_refused,
    budget_exhausted,
    handler_missing,
};

inline const char* refusal_name(Refusal refusal) noexcept {
    switch (refusal) {
        case Refusal::none: return "none";
        case Refusal::record_unreadable: return "the 0x40-byte view record is not readable";
        case Refusal::address_missing: return "the address at record+0x28 is not a 48-bit console address";
        case Refusal::mapping_invalid: return "the record's component mapping word has no always-set bit";
        case Refusal::dimension_unsupported: return "the description is not a texture dimension";
        case Refusal::format_unsupported: return "the console format has no modelled footprint";
        case Refusal::layout_not_linear: return "the description layout is not the measured linear one";
        case Refusal::samples_unsupported: return "the description is not a single-sample texture";
        case Refusal::flags_gpu_written:
            return "the description carries a GPU-written flag (render target, depth-stencil, unordered access or "
                   "shader-resource denied)";
        case Refusal::extent_unsupported: return "the described extent, array or mip count is outside the port's bounds";
        case Refusal::payload_over_cap: return "subresource 0 is larger than the port's per-texture cap";
        case Refusal::destination_unwritable:
            return "the destination is not a readable, 16-byte-aligned 32-byte descriptor slot";
        case Refusal::address_unreadable:
            return "the address is not readable in this process (not a title VA or a paired CPU view)";
        case Refusal::count_size_mismatch:
            return "the readable bytes at the address are fewer than subresource 0 (count/size mismatch)";
        case Refusal::creation_shape_mismatch:
            return "a created resource exists at the address but not the publication's shape";
        case Refusal::create_refused: return "the layer refused the committed texture";
        case Refusal::fill_refused: return "the subresource-0 fill failed";
        case Refusal::budget_exhausted: return "the port's texture count or byte budget is reached";
        case Refusal::handler_missing:
            return "no slot-133 placed-resource implementation is registered for this device";
    }
    return "unclassified";
}

struct FormatFootprint {
    unsigned block_x = 1;
    unsigned block_y = 1;
    unsigned bytes = 0;  // bytes per block; one texel for every uncompressed format
};

// The seven console formats measured at this slot (0x1c/1d/1e/29/3d/41/43), their neighbours, and the block-compressed
// families the layer already maps. Anything else is refused by name instead of guessed.
inline bool console_footprint(DXGI_FORMAT format, FormatFootprint& out) {
    switch (static_cast<int>(format)) {
        case 61: out = {1, 1, 1}; return true;    // R8_UNORM
        case 65: out = {1, 1, 1}; return true;    // A8_UNORM (sampled through the R8 byte)
        case 28:                                  // R8G8B8A8_UNORM
        case 29:                                  // R8G8B8A8_UNORM_SRGB
        case 30:                                  // R8G8B8A8_UINT
        case 32: out = {1, 1, 4}; return true;    // R8G8B8A8_SINT
        case 41: out = {1, 1, 4}; return true;    // R32_FLOAT
        case 67: out = {1, 1, 4}; return true;    // R9G9B9E5_SHAREDEXP
        case 49: out = {1, 1, 2}; return true;    // R8G8_UNORM
        case 56: out = {1, 1, 2}; return true;    // R16_UNORM
        case 87:                                  // B8G8R8A8_UNORM
        case 88: out = {1, 1, 4}; return true;    // B8G8R8X8_UNORM
        case 70: case 71: case 72: out = {4, 4, 8}; return true;   // BC1
        case 73: case 74: case 75: out = {4, 4, 16}; return true;  // BC2
        case 76: case 77: case 78: out = {4, 4, 16}; return true;  // BC3
        case 79: case 80: case 81: out = {4, 4, 8}; return true;   // BC4
        case 82: case 83: case 84: out = {4, 4, 16}; return true;  // BC5
        case 94: case 95: case 96: out = {4, 4, 16}; return true;  // BC6H
        case 97: case 98: case 99: out = {4, 4, 16}; return true;  // BC7
        default: return false;
    }
}

// The peer rule, re-derived: a texture read from memory carries no GPU-written flag and is single-sample.
inline bool read_only_texture(const D3D12_RESOURCE_DESC& desc) {
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE1D &&
        desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
        desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE3D)
        return false;
    if (UINT(desc.Flags) & kGpuWrittenFlags) return false;
    if (desc.SampleDesc.Count != 1 || desc.SampleDesc.Quality != 0) return false;
    return true;
}

// A console texture layout this port can fill row-major: UNKNOWN (0), ROW_MAJOR (1), or the console's explicit linear
// marker 0x100 the title's own description helper writes. A swizzle mode would need a detile and is refused.
inline bool linear_layout(UINT layout) { return layout == 0 || layout == 1 || layout == 0x100; }

// Subresource 0 (mip 0, layer 0, slice 0) in bytes, row-major. False when it is empty or larger than `max_bytes`.
inline bool subresource0(const D3D12_RESOURCE_DESC& desc, const FormatFootprint& footprint, std::uint64_t max_bytes,
                         std::uint64_t& row_bytes, std::uint64_t& rows, std::uint64_t& bytes) {
    row_bytes = rows = bytes = 0;
    if (!footprint.block_x || !footprint.block_y || !footprint.bytes) return false;
    const std::uint64_t blocks_x = (desc.Width + footprint.block_x - 1) / footprint.block_x;
    const std::uint64_t blocks_y = (std::uint64_t(desc.Height) + footprint.block_y - 1) / footprint.block_y;
    row_bytes = blocks_x * footprint.bytes;
    rows = blocks_y;
    if (!row_bytes || !rows || row_bytes > UINT32_MAX) return false;
    // The measured publications hand the whole array/depth block contiguously (1x1x6 reads six dwords, the 1280x720
    // case one slice), so subresource 0 covers every slice of the mip: the count assertion reads the payload, not
    // D3D12's per-slice subresource.
    const std::uint64_t slices =
        (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D || desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
         desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
            ? std::uint64_t(desc.DepthOrArraySize ? desc.DepthOrArraySize : 1)
            : 1;
    if (slices > UINT32_MAX / (row_bytes * rows)) return false;
    bytes = row_bytes * rows * slices;
    if (!bytes || bytes > max_bytes || bytes > UINT32_MAX) return false;
    return true;
}

// The SRV the measured pair path builds from the publication (view dimension from the resource dimension and the
// array size, mip 0, the whole mip count, min LOD 0), so the T# publication is the measured one.
inline bool view_desc(const D3D12_RESOURCE_DESC& publication, D3D12_SHADER_RESOURCE_VIEW_DESC& srv) {
    srv = {};
    srv.Format = publication.Format;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    switch (publication.Dimension) {
        case D3D12_RESOURCE_DIMENSION_TEXTURE1D:
            if (publication.DepthOrArraySize > 1) {
                srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1DARRAY;
                srv.Texture1DArray = {0, publication.MipLevels, 0, publication.DepthOrArraySize, 0.0f};
            } else {
                srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1D;
                srv.Texture1D = {0, publication.MipLevels, 0.0f};
            }
            return true;
        case D3D12_RESOURCE_DIMENSION_TEXTURE2D:
            if (publication.SampleDesc.Count > 1) return false;
            if (publication.DepthOrArraySize > 1) {
                srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                srv.Texture2DArray = {0, publication.MipLevels, 0, publication.DepthOrArraySize, 0, 0.0f};
            } else {
                srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srv.Texture2D = {0, publication.MipLevels, 0, 0.0f};
            }
            return true;
        case D3D12_RESOURCE_DIMENSION_TEXTURE3D:
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            srv.Texture3D = {0, publication.MipLevels, 0.0f};
            return true;
        default:
            return false;
    }
}

// The committed stand-in's description: the publication with only the PC layout, the read-only flags and the sample
// count replaced, the rule the slot-133 texture path applies before it creates a committed texture.
inline D3D12_RESOURCE_DESC host_desc(const D3D12_RESOURCE_DESC& publication) {
    D3D12_RESOURCE_DESC host = publication;
    host.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    host.Flags = D3D12_RESOURCE_FLAG_NONE;
    host.SampleDesc.Count = 1;
    host.SampleDesc.Quality = 0;
    return host;
}

// The runtime half of the bound: does the address hold the whole subresource 0? `readable_bytes` is what the caller
// could read at the address (through the CPU half of a GPU-view pair when there is one).
inline Refusal check_readable(std::uint64_t readable_bytes, std::uint64_t expected_bytes) {
    if (!expected_bytes) return Refusal::count_size_mismatch;
    if (!readable_bytes) return Refusal::address_unreadable;
    if (readable_bytes < expected_bytes) return Refusal::count_size_mismatch;
    return Refusal::none;
}

struct Plan {
    AddressView view{};
    D3D12_RESOURCE_DESC publication{};
    D3D12_RESOURCE_DESC host{};
    FormatFootprint footprint{};
    std::uint64_t row_bytes = 0;
    std::uint64_t rows = 0;
    std::uint64_t bytes = 0;
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
};

// Everything that can be decided without touching title memory: the record decode, the read-only/single-sample gate,
// the linear layout, the format footprint, the subresource-0 bound and the SRV. The runtime adds the address read
// (check_readable), the creation lookup and the create/fill/publish.
inline Refusal plan_view(const D3D12_RESOURCE_DESC& publication, const void* record, std::size_t record_bytes,
                         std::uint64_t max_bytes, Plan& out) {
    if (!record || record_bytes < kRecordBytes) return Refusal::record_unreadable;
    Plan plan{};
    if (!decode_address_view(record, record_bytes, plan.view)) {
        const auto* raw = static_cast<const std::uint8_t*>(record);
        std::uint64_t address = 0;
        std::memcpy(&address, raw + kAddressOffset, sizeof(address));
        return (!address || address >= kAddressLimit) ? Refusal::address_missing : Refusal::mapping_invalid;
    }
    if (publication.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE1D &&
        publication.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
        publication.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE3D)
        return Refusal::dimension_unsupported;
    if (UINT(publication.Flags) & kGpuWrittenFlags) return Refusal::flags_gpu_written;
    if (!linear_layout(UINT(publication.Layout))) return Refusal::layout_not_linear;
    if (publication.SampleDesc.Count != 1 || publication.SampleDesc.Quality != 0) return Refusal::samples_unsupported;
    if (!publication.Width || publication.Width > kMaxDimension) return Refusal::extent_unsupported;
    if (!publication.Height || publication.Height > kMaxDimension) return Refusal::extent_unsupported;
    if (publication.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D && publication.Height != 1)
        return Refusal::extent_unsupported;
    if (!publication.DepthOrArraySize || publication.DepthOrArraySize > kMaxLayers)
        return Refusal::extent_unsupported;
    if (publication.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D && publication.DepthOrArraySize > kMaxVolumeDepth)
        return Refusal::extent_unsupported;
    if (!publication.MipLevels || publication.MipLevels > kMaxMipLevels) return Refusal::extent_unsupported;
    FormatFootprint footprint{};
    if (!console_footprint(publication.Format, footprint)) return Refusal::format_unsupported;
    if (!subresource0(publication, footprint, max_bytes, plan.row_bytes, plan.rows, plan.bytes))
        return Refusal::payload_over_cap;
    if (!view_desc(publication, plan.srv)) return Refusal::dimension_unsupported;
    plan.publication = publication;
    plan.host = host_desc(publication);
    plan.footprint = footprint;
    out = plan;
    return Refusal::none;
}

}  // namespace palmetto::slot70view
