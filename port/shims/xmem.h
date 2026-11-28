#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace rt::xmem {

bool commit_physical_range(const void* address, std::size_t size);
bool commit_physical_pages(const std::uint64_t* page_array, std::size_t count);

// The allocation probe (docs/vertex_buffer_va.md section 15): whether `address` lies in a range an XMemVirtualAlloc
// answer recorded while PALMETTO_ALLOC_WATCH is set, with the raw title caller address and the entry point that served
// it (1 = XMemVirtualAlloc). False when the switch is off or no recorded answer contains the address. The registry is
// append-only and bounded, so a range freed later still answers yes: the probe asks where the bytes came from.
bool served_range(const void* address, std::uint64_t* caller, std::uint8_t* kind);

// ---- The opt-in arena-layout probe and arms (docs/vertex_buffer_va.md section 19) --------------------------------
//
// The title's classed heap lives in memory this shim's XMemVirtualAlloc answered. The measured boot put the title's own
// allocator object, the stage-3 command object (the job) and the constant table's zero-byte block in one MEM_PRIVATE
// committed region at a host-chosen base, 0x81174e0 bytes into it (region 0x212c9000 bytes; section 19.3). The console's
// allocator layout is not observable, so where that region sits - its base, its alignment and the address space in
// front of it - is a choice this runtime makes. The arms below make one such choice explicit and record what the
// title's own allocator then does with it. Off by default: with neither switch set the default path is unchanged.
//
// PALMETTO_XMEM_LAYOUT=<mode>[:<bytes>]:
//   log           record every XMemVirtualAlloc answer of at least 1 MiB (request, answer, caller, VirtualQuery)
//   prefix:<hex>  serve the target call `bytes` further into a larger reservation (the prefix stays reserved)
//   align:<hex>   require the target answer to be aligned to `bytes` (a power of two, at least 4 KiB)
//   guard:<hex>   allocate `bytes` before serving the target answer (an address-space guard)
// PALMETTO_XMEM_LAYOUT_CALLER=<hex rva> is the measured title caller of the answer a prefix, align or guard arm targets;
// a targeted mode without a usable caller records nothing, and `log` needs no caller.
enum class XmemLayoutMode : std::uint8_t {
    none = 0,
    log = 1,
    prefix = 2,
    align = 3,
    guard = 4,
};

struct XmemLayoutPlan {
    XmemLayoutMode mode = XmemLayoutMode::none;
    std::uint64_t argument = 0;    // bytes: the prefix/guard length, or the required alignment
    std::uint64_t caller_rva = 0;  // the title module RVA the arm targets; 0 when unset
    bool enabled() const { return mode != XmemLayoutMode::none; }
    bool targeted() const {
        return mode == XmemLayoutMode::prefix || mode == XmemLayoutMode::align || mode == XmemLayoutMode::guard;
    }
    bool targets(std::uint64_t rva) const { return targeted() && caller_rva != 0 && rva == caller_rva; }
};

// Parse the two switch values (either may be null). Anything unrecognised is XmemLayoutMode::none, which is the
// default path; a targeted mode without a usable caller is also none. Pure, so the GPU-free xmem test checks it.
XmemLayoutPlan layout_plan_from(const char* layout, const char* caller);

// The process's plan, parsed once. One relaxed load per XMemVirtualAlloc call when no switch is set.
const XmemLayoutPlan& layout_plan();

// ---- The GPU-view reservation pair (docs/peer_port_movie.md, the implemented rank-5 port) ------------------------
//
// MEASURED in this title (docs/peer_port_movie.md section 11.1): XMemVirtualAlloc reserves the same span of 64 KiB
// pages twice, back to back - a CPU-readable PAGE_READWRITE window first (caller game+0x1e1d00f, 0x600000000 bytes,
// attribute word 0x21) and a PAGE_GRAPHICS_NOACCESS | PAGE_NOACCESS window of the same size immediately after it
// (caller game+0x1e1d03e, attribute word 0x3), contiguous with it in the measured boot. On the console the second is a
// GPU-only view of the first's physical pages; this shim maps the title's pages into the first only, so a placed
// resource whose console VA falls in the second has its bytes at the same offset in the first. The peers that name the
// same arrangement are XCL's `kernelx::mirrors` (the reservation pair, its GPU-view test and `source`) and Five Star's
// `XMemReservation.CpuView` ("the CPU reservation of the same size made just before it") - read as evidence for the
// mechanism, never as a code source.
//
// The pure half is here and unit-tested by port/test/xmem_test.cpp: the switch text, the measured pair rule, the
// bounded record of the reservations and pairs, and the translation of a GPU-view VA to its CPU-view address. The
// impure half is in port/shims/xmem.cpp (record at each reserve-only 64 KiB window; answer the resolve hook) and the
// consumer is the title-placed texture import in port/shims/d3d12_vulkan_device.cpp (its pages are read through the
// answer, and the per-submission refresh compares the same view). The default is OFF: with PALMETTO_GPU_VIEW_PAIR
// unset nothing is recorded, the hook answers "unavailable", and the import reads the console placement VA exactly as
// before this port.
enum class GpuViewPairMode : std::uint8_t {
    off = 0,
    on = 1,
};

struct GpuViewPairPlan {
    GpuViewPairMode mode = GpuViewPairMode::off;
    bool trace = false;  // PALMETTO_GPU_VIEW_PAIR_TRACE: the record/resolve lines, the path unchanged
    bool enabled() const { return mode == GpuViewPairMode::on; }
};

// The pure parse. `pair` accepts `on`/`1`/`yes`/`true` (case-insensitive) as the switch's on value; unset, empty, `0`,
// `off` and any unknown word are off, never a guess. `trace` is any value other than unset/empty/`0`.
GpuViewPairPlan gpu_view_pair_plan_from(const char* pair, const char* trace);

// One reservation the title made: a reserve-only 64 KiB-page window, with its CPU protection after the console
// graphics bits are dropped (port/shims/xmem.cpp's host_protect).
struct GpuViewReservation {
    std::uint64_t base = 0;
    std::uint64_t size = 0;
    std::uint32_t protect = 0;
};

inline constexpr std::uint32_t gpu_view_protect_noaccess = 0x01;   // PAGE_NOACCESS
inline constexpr std::uint32_t gpu_view_protect_readonly = 0x02;   // PAGE_READONLY
inline constexpr std::uint32_t gpu_view_protect_readwrite = 0x04;  // PAGE_READWRITE
inline constexpr std::uint64_t gpu_view_page_bytes = 0x10000;      // the console's 64 KiB page

// The two shapes the measured pair is made of. A reservation with any other protection is not recorded: a committed
// allocation is CPU-addressable in this shim and needs no pairing, and an execute/guard protection is not the pair.
inline bool gpu_view_shaped(const GpuViewReservation& reservation) {
    return reservation.base && reservation.size &&
           reservation.base % gpu_view_page_bytes == 0 && reservation.size % gpu_view_page_bytes == 0;
}

inline bool gpu_view_is_gpu_only(const GpuViewReservation& reservation) {
    return gpu_view_shaped(reservation) && (reservation.protect & 0xffu) == gpu_view_protect_noaccess;
}

inline bool gpu_view_is_cpu_readable(const GpuViewReservation& reservation) {
    const std::uint32_t cpu = reservation.protect & 0xffu;
    return gpu_view_shaped(reservation) &&
           (cpu == gpu_view_protect_readonly || cpu == gpu_view_protect_readwrite);
}

// The measured pair rule: a CPU-readable reservation made just before a GPU-only reservation of the same size, with
// the two ranges contiguous (`cpu.base + cpu.size == gpu.base` - the measured boot's arrangement, and what says the
// two were reserved as one span on the console). False for anything else; the caller records the GPU-only reservation
// as unpaired so the resolve names the refusal instead of reading a window that holds no pages.
inline bool gpu_view_pair_rule(const GpuViewReservation& cpu, const GpuViewReservation& gpu) {
    return gpu_view_is_cpu_readable(cpu) && gpu_view_is_gpu_only(gpu) && cpu.size == gpu.size &&
           cpu.base <= UINT64_MAX - cpu.size && cpu.base + cpu.size == gpu.base;
}

// Translate a console VA inside the GPU-view reservation to the same offset in the paired CPU reservation. `bytes`
// must fit inside the reservation: a texture that reaches past its end cannot be read through the pair (the caller
// refuses it by name).
inline bool gpu_view_translate(std::uint64_t gpu_va, std::uint64_t bytes, const GpuViewReservation& gpu,
                               const GpuViewReservation& cpu, std::uint64_t& cpu_va) {
    if (!bytes || gpu_va < gpu.base) return false;
    const std::uint64_t offset = gpu_va - gpu.base;
    if (offset >= gpu.size || bytes > gpu.size - offset) return false;
    cpu_va = cpu.base + offset;
    return true;
}

// What the resolve hook answers for one request.
enum class GpuViewResolve : std::uint8_t {
    // No pairing is on, or the VA is not in a GPU-view reservation this table knows: the caller keeps its pre-port
    // source (the console placement VA), so the default path is byte-identical.
    unavailable = 0,
    // The VA is inside a paired GPU-view reservation and `cpu_va` holds the same offset in its CPU view.
    paired = 1,
    // The VA is inside a GPU-view reservation with no usable pair. Reading it would read a window with no pages (or
    // with pages mapped nowhere), so the caller refuses by name rather than importing what is there.
    gpu_only = 2,
};

// The bounded record. Sized to the measured population (one pair in every boot read) with room for a re-created
// span: eight CPU-view candidates, eight pairs and eight unpaired GPU-view reservations, newest candidates kept. The
// record is append-only for the process's lifetime because the shim never sees the title's VirtualFree of these
// windows; that is why it is bounded (docs/peer_port_movie.md section 11.5 names it a limit).
class GpuViewPairTable {
public:
    static constexpr std::size_t max_views = 8;
    static constexpr std::size_t max_pairs = 8;
    static constexpr std::size_t max_gpu_only = 8;

    enum class Recorded : std::uint8_t {
        ignored = 0,   // not the shape of the pair (a committed allocation, an execute protection, ...)
        cpu_view = 1,  // a CPU-readable reservation: a candidate for the GPU view made just after it
        paired = 2,    // a GPU-only reservation paired with a candidate: the mechanism is now armed for its VAs
        gpu_only = 3,  // a GPU-only reservation with no pair: its VAs resolve to `gpu_only` (a named refusal)
        refused = 4,   // a pair or an entry a bound dropped: the caller logs it once
    };

    struct Pair {
        GpuViewReservation cpu;
        GpuViewReservation gpu;
    };

    // Record one reservation, in creation order. A duplicate CPU-readable reservation is `ignored` (a window is
    // recorded once per XMemVirtualAlloc answer).
    Recorded record(const GpuViewReservation& reservation) {
        if (gpu_view_is_cpu_readable(reservation)) {
            for (std::size_t i = 0; i < view_count_; ++i) {
                if (views_[i].base == reservation.base && views_[i].size == reservation.size) return Recorded::ignored;
            }
            if (view_count_ == max_views) {  // keep the newest: the pair is made together, so the newest candidates matter
                for (std::size_t i = 1; i < max_views; ++i) {
                    views_[i - 1] = views_[i];
                    claimed_[i - 1] = claimed_[i];
                }
                --view_count_;
                ++refused_;
            }
            views_[view_count_] = reservation;
            claimed_[view_count_] = false;
            ++view_count_;
            return Recorded::cpu_view;
        }
        if (!gpu_view_is_gpu_only(reservation)) return Recorded::ignored;
        // Newest first: the measured pair is the two reservations made together.
        for (std::size_t i = view_count_; i-- > 0;) {
            if (claimed_[i] || !gpu_view_pair_rule(views_[i], reservation)) continue;
            if (pair_count_ == max_pairs) {
                ++refused_;
                return Recorded::refused;
            }
            claimed_[i] = true;
            pairs_[pair_count_].cpu = views_[i];
            pairs_[pair_count_].gpu = reservation;
            ++pair_count_;
            return Recorded::paired;
        }
        if (gpu_only_count_ == max_gpu_only) {
            ++refused_;
            return Recorded::refused;
        }
        gpu_only_[gpu_only_count_++] = reservation;
        return Recorded::gpu_only;
    }

    // The CPU-view address behind `gpu_va` when it is inside a pair, or the answer that the VA is inside an unpaired
    // GPU-view reservation. A request inside a pair's GPU window that does not fit the window is `gpu_only` too: the
    // caller must refuse it, not fall back to reading the window itself. The resolve is a scan of at most eight pairs
    // and eight unpaired ranges.
    GpuViewResolve resolve(std::uint64_t gpu_va, std::uint64_t bytes, std::uint64_t& cpu_va) const {
        if (!gpu_va) return GpuViewResolve::unavailable;
        for (std::size_t i = 0; i < pair_count_; ++i) {
            const GpuViewReservation& gpu = pairs_[i].gpu;
            if (gpu_va < gpu.base || gpu_va - gpu.base >= gpu.size) continue;
            // Inside this pair's GPU window: either the whole request translates, or it cannot be read through the pair.
            if (gpu_view_translate(gpu_va, bytes, gpu, pairs_[i].cpu, cpu_va)) return GpuViewResolve::paired;
            return GpuViewResolve::gpu_only;
        }
        for (std::size_t i = 0; i < gpu_only_count_; ++i) {
            if (gpu_va >= gpu_only_[i].base && gpu_va - gpu_only_[i].base < gpu_only_[i].size)
                return GpuViewResolve::gpu_only;
        }
        return GpuViewResolve::unavailable;
    }

    // Whether [va, va + bytes) is inside the CPU half of a pair: the boot's measure of the pages the title maps into the
    // view the GPU samples (port/shims/xmem.cpp counts them; docs/peer_port_movie.md section 11.4).
    bool is_pair_cpu_span(std::uint64_t va, std::uint64_t bytes) const {
        for (std::size_t i = 0; i < pair_count_; ++i) {
            const GpuViewReservation& cpu = pairs_[i].cpu;
            if (va < cpu.base || !bytes) continue;
            const std::uint64_t offset = va - cpu.base;
            if (offset < cpu.size && bytes <= cpu.size - offset) return true;
        }
        return false;
    }

    std::size_t pairs() const { return pair_count_; }
    std::size_t gpu_only_ranges() const { return gpu_only_count_; }
    std::size_t refused() const { return refused_; }
    const Pair& pair(std::size_t index) const { return pairs_[index]; }

    void clear() {
        for (std::size_t i = 0; i < max_views; ++i) {
            views_[i] = GpuViewReservation{};
            claimed_[i] = false;
        }
        for (std::size_t i = 0; i < max_pairs; ++i) pairs_[i] = Pair{};
        for (std::size_t i = 0; i < max_gpu_only; ++i) gpu_only_[i] = GpuViewReservation{};
        view_count_ = pair_count_ = gpu_only_count_ = refused_ = 0;
    }

private:
    GpuViewReservation views_[max_views]{};
    bool claimed_[max_views]{};
    std::size_t view_count_ = 0;
    Pair pairs_[max_pairs]{};
    std::size_t pair_count_ = 0;
    GpuViewReservation gpu_only_[max_gpu_only]{};
    std::size_t gpu_only_count_ = 0;
    std::size_t refused_ = 0;
};

// The runtime's hooks, filled in by port/shims/xmem.cpp; a GPU-free binary that links no xmem keeps them null and the
// layer's placed-texture import reads the console placement VA exactly as it did before this port. `cpu_va` is
// written only for `paired`.
using GpuViewResolveFn = GpuViewResolve (*)(std::uint64_t gpu_va, std::uint64_t bytes, std::uint64_t* cpu_va);
using GpuViewCountFn = std::uint64_t (*)();
inline GpuViewResolveFn gpu_view_resolve = nullptr;
inline GpuViewCountFn gpu_view_pairs = nullptr;             // pairs recorded
inline GpuViewCountFn gpu_view_resolved = nullptr;          // resolved requests (a placed texture read through the pair)
inline GpuViewCountFn gpu_view_refused = nullptr;           // requests inside an unpaired GPU-view reservation
inline GpuViewCountFn gpu_view_cpu_map_pages = nullptr;     // 64 KiB pages the title mapped into a paired CPU view

// Test seam (port/test/xmem_test.cpp): overrides the environment parse for the rest of the process and returns the plan
// now in effect. The production path never calls it; xmem.cpp implements it.
GpuViewPairPlan set_gpu_view_pair_plan(GpuViewPairPlan plan);

// ---- PALMETTO_GPU_VIEW_POPULATE: the population half of the GPU-view pairing (docs/peer_port_movie.md section 18) ----
//
// The pairing above is the addressing half: a placed texture's console VA resolves to the same offset in the title's CPU
// reservation, and the one-shot import copies subresource 0 once. The measured boot (docs/peer_port_movie.md section
// 11.4, section 20.31) then logs imports of 8,294,400 B and 2,073,600 B placed textures through the pair, but the title
// writes the same pages afterwards (the deferred fill and the streamed frame), and `placed_imported_` stops every later
// import: the image keeps the frame the first import took, and a head that was all zero when it was imported stays zero
// for the process's lifetime. This section is the pure half of the bounded population: the switch and its per-submission
// budget, the cheap head hash the walk compares, the dirty-range table the shim's page-write hook marks and the walk
// consumes, and the one-line boot report.
//
// Off by default. With the switch unset nothing is armed, no range is marked, the import cap stays 16 MiB and no report
// line prints: the default path is the tree's one-shot import, byte for byte.
enum class GpuViewPopulateMode : std::uint8_t {
    off = 0,
    on = 1,
};

// PALMETTO_GPU_VIEW_POPULATE:
//   unset, empty, `0`, `off` or any unknown word   the tree before this port: the one-shot import, the 16 MiB cap, no
//                                                   shadow, no walk, no line.
//   `on`, `1`, `yes`, `true` (case-insensitive)    re-copy subresource 0 of a title-placed texture that was imported
//                                                   through a pair when its pages changed, before the submission that can
//                                                   sample it, bounded per submission (below).
//   `on:<textures>:<bytes>` (or `on::<bytes>`)      the same, with either per-submission bound overridden. A missing or
//                                                   unreadable field keeps its default; the switch is never enabled by a
//                                                   typo.
struct GpuViewPopulatePlan {
    GpuViewPopulateMode mode = GpuViewPopulateMode::off;
    std::uint32_t max_textures = 4;                    // at most this many re-copies in one submission
    std::uint64_t max_bytes = std::uint64_t(8) << 20;  // at most this many bytes re-copied in one submission
    std::uint64_t head_bytes = 64;                     // the cheap change hash's window (the first bytes of subresource 0)
    bool enabled() const { return mode == GpuViewPopulateMode::on; }
};

// The import size cap a paired placed texture gets while the walk is on. The pre-port cap is 16 MiB (sized to the
// measured 512 B - 65,024 B title-written population, docs/texture_import.md); the population the pair serves is the
// placed texture itself - a 4K R8 subresource is 8,294,400 B, a 4K RGBA8 one 33,177,600 B, a 1440p R8 one 2,073,600 B -
// so the cap is 64 MiB while the switch is on, which covers the 4K RGBA8 case with room for another plane. The
// PALMETTO_TEXTURE_IMPORT_MAX value switch still overrides either default; the recommended arm value is 67108864.
inline constexpr std::uint64_t gpu_view_populate_import_cap = std::uint64_t(64) << 20;

// The pure parse of the switch text. Case-insensitive on the mode word only; numbers are decimal or 0x hex.
GpuViewPopulatePlan gpu_view_populate_plan_from(const char* value);

// The process's plan, parsed once from the environment (implemented in port/shims/xmem.cpp; the device reaches it
// through the hook below, so a GPU test binary that links no xmem sees the default, off).
using GpuViewPopulatePlanFn = GpuViewPopulatePlan (*)();
inline GpuViewPopulatePlanFn gpu_view_populate = nullptr;

// Test seam (port/test/xmem_test.cpp): overrides the process plan and returns the plan now in effect.
GpuViewPopulatePlan set_gpu_view_populate_plan(GpuViewPopulatePlan plan);

// What one submission may re-copy: at most `max_textures` whole subresources and at most `max_bytes` bytes, both from
// the plan. A subresource larger than the whole byte bound is never admitted (the arm raises the bound with
// `on:<textures>:<bytes>`); the round-robin walk defers it to the next submission instead of spending the bound on a
// partial copy, which would leave the image half old and half new.
class GpuViewPopulateBudget {
public:
    explicit GpuViewPopulateBudget(const GpuViewPopulatePlan& plan)
        : max_textures_(plan.max_textures), remaining_(plan.max_bytes) {}
    bool take(std::uint64_t bytes) {
        if (!bytes || admitted_ >= max_textures_ || bytes > remaining_) return false;
        remaining_ -= bytes;
        ++admitted_;
        return true;
    }
    std::uint32_t admitted() const { return admitted_; }
    std::uint32_t max_textures() const { return max_textures_; }
    std::uint64_t remaining() const { return remaining_; }

private:
    std::uint32_t max_textures_ = 0;
    std::uint32_t admitted_ = 0;
    std::uint64_t remaining_ = 0;
};

// The dirty-range table: the CPU spans of the placed textures imported through a pair, and the flag the shim's
// page-write hook sets when its own delivery paths (port/shims/xmem.cpp: write_physical_pages and the guarded-view
// delivery) write a physical page a span maps. Bounded to 32 spans (the measured population is a few textures a boot);
// a span is armed when the import succeeded, taken (and cleared) by the walk, forgotten when the texture leaves it.
class GpuViewDirtyTable {
public:
    static constexpr std::size_t max_spans = 32;
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    enum class Arm : std::uint8_t {
        armed = 0,    // the span is now tracked
        already = 1,  // the same CPU span is already armed (the import retried)
        full = 2,     // the table's bound is reached: the caller keeps the hash compare only
        invalid = 3,  // a null span or one whose end would wrap the address space
    };
    struct Span {
        std::uint64_t base = 0;
        std::uint64_t size = 0;
        bool dirty = false;
    };

    Arm arm(std::uint64_t cpu_va, std::uint64_t bytes);
    bool forget(std::uint64_t cpu_va);
    // Marks every armed span [address, address + bytes) intersects and returns how many were clean before.
    std::size_t mark(std::uint64_t address, std::uint64_t bytes);
    // The index of the span containing `address`, or npos.
    std::size_t span_at(std::uint64_t address) const;
    std::size_t index_of(std::uint64_t cpu_va) const;
    // Marks the span at `index` (the page-write hook's identity match) and returns whether it was clean before.
    bool mark_span(std::size_t index);
    // The conservative fallback when the shim's reverse page index overflows: every span is dirty.
    std::size_t mark_all();
    // Returns the span's flag and clears it: the walk's one read of the page-write hook's verdict.
    bool take(std::uint64_t cpu_va);
    bool dirty(std::uint64_t cpu_va) const;
    std::size_t spans() const { return count_; }
    std::uint64_t marks() const { return marks_; }  // spans flagged by mark/mark_span/mark_all since the process started
    const Span& span(std::size_t index) const { return spans_[index]; }
    void clear();

private:
    Span spans_[max_spans]{};
    std::size_t count_ = 0;
    std::uint64_t marks_ = 0;
};

// The page-write hooks port/shims/xmem.cpp fills in. A GPU-free test binary that links no xmem keeps them null and the
// device's walk is the hash compare alone.
using GpuViewDirtyArmFn = bool (*)(std::uint64_t cpu_va, std::uint64_t bytes);
using GpuViewDirtyForgetFn = void (*)(std::uint64_t cpu_va);
using GpuViewDirtyTakeFn = bool (*)(std::uint64_t cpu_va);
using GpuViewDirtyMarkFn = void (*)(std::uint64_t cpu_va);
using GpuViewDirtyCountFn = std::uint64_t (*)();
inline GpuViewDirtyArmFn gpu_view_dirty_arm = nullptr;   // false: off, the span bound is full, or the range is invalid
inline GpuViewDirtyForgetFn gpu_view_dirty_forget = nullptr;
inline GpuViewDirtyTakeFn gpu_view_dirty_take = nullptr;  // the page-write hook's verdict for one span
// Re-flags a span whose verdict the walk took but could not spend (a refused copy): the next submission retries it.
inline GpuViewDirtyMarkFn gpu_view_dirty_mark = nullptr;
inline GpuViewDirtyCountFn gpu_view_dirty_marks = nullptr;  // write marks the hook recorded

// FNV-1a over the first `look` bytes of a subresource: the cheap change signal the walk takes before it spends the
// re-copy budget. A changed first 64 bytes is a write at the head; a change past the window is caught by the page-write
// hook (a delivery through the paired CPU span) or by the plane-refresh shadow compare when that switch is on. Pure and
// zero-length safe, so the xmem test checks it.
inline std::uint64_t gpu_view_head_hash(const std::uint8_t* bytes, std::size_t look) {
    std::uint64_t hash = 0xcbf29ce484222325ull;  // FNV-1a offset basis
    if (!bytes) return hash;
    for (std::size_t i = 0; i < look; ++i) {
        hash ^= std::uint64_t(bytes[i]);
        hash *= 0x100000001b3ull;  // FNV-1a prime
    }
    return hash;
}

// The boot's counters (one line, the style of the plane-refresh report). Sums are 64-bit: a boot submits tens of
// thousands of times.
struct GpuViewPopulateCounters {
    std::uint64_t submissions = 0;     // per-submission walks entered with the switch on
    std::uint64_t tracked = 0;         // texture-submission pairs walked
    std::uint64_t hashed = 0;          // cheap head hashes taken
    std::uint64_t dirty = 0;           // page-write-hook marks that made a re-copy happen
    std::uint64_t changed = 0;         // walks that found a change (hash or hook)
    std::uint64_t unchanged = 0;       // walks whose head hash matched and no hook mark
    std::uint64_t uploaded = 0;        // re-copies that reached the image
    std::uint64_t upload_bytes = 0;    // bytes re-copied
    std::uint64_t deferred = 0;        // walked textures the submission's budget did not admit
    std::uint64_t unreadable = 0;      // title pages not readable at compare time (left as they were)
    std::uint64_t dropped = 0;         // textures that left the walk (shape change, a failed re-copy)
};

// The one-line report, written into `out` (empty text when `out` is null or too small); pure.
inline void write_gpu_view_populate_report(const GpuViewPopulateCounters& counters, char* out, std::size_t bytes) {
    if (!out || !bytes) return;
    std::snprintf(out, bytes,
                  "GPU-view populate: %llu walked (texture-submission), %llu submission(s), %llu hashed, %llu "
                  "dirty-marked, %llu changed, %llu unchanged, %llu re-copied (%llu B), %llu deferred, %llu unreadable, "
                  "%llu dropped",
                  static_cast<unsigned long long>(counters.tracked), static_cast<unsigned long long>(counters.submissions),
                  static_cast<unsigned long long>(counters.hashed), static_cast<unsigned long long>(counters.dirty),
                  static_cast<unsigned long long>(counters.changed), static_cast<unsigned long long>(counters.unchanged),
                  static_cast<unsigned long long>(counters.uploaded),
                  static_cast<unsigned long long>(counters.upload_bytes),
                  static_cast<unsigned long long>(counters.deferred),
                  static_cast<unsigned long long>(counters.unreadable),
                  static_cast<unsigned long long>(counters.dropped));
}

// ---- implementation (pure, inline) -------------------------------------------------------------------------------

// Console queue slot 31 (CopyPageMappingsBatchX, port/shims/d3d12_xs_device.cpp): the command-object proxy is also
// compiled into GPU-free test binaries that link no xmem, so the mapping primitive is a hook this file's
// implementation fills in and a test can replace. Each call gives `pages` 64 KiB destination pages a second view of
// the physical pages already mapped at `source` (or the one page at `source` repeated for every destination page),
// so both addresses are the one memory; a source page with nothing mapped leaves its destination page unmapped, and
// a null `source` unmaps them all. False, with the last error set, for an unaligned address or a destination outside
// a physical-page window. A null hook keeps the proxy's honest "past the public chain" refusal.
using CopyPageMappingsFn = bool (*)(void* destination, const void* source, std::uint64_t pages, bool repeat_first);
inline CopyPageMappingsFn copy_page_mappings_fn = nullptr;

// The DirectStorage page-list resolver (port/shims/dstorage.cpp, docs/page_resolver.md): the writable CPU address of the
// 64 KiB backing page `page_number`, or null for a number that is not a live physical page (0, never allocated, freed).
// The backing is committed before it is returned, so a copy through the view needs no first touch; a title mapping of
// the same page sees the bytes because a physical page here has exactly one backing (xmem maps that backing at the
// console VA, there is no second/paired view - docs/cpu_view_mapping.md section 2). The address is valid while the page
// number is live, which the console contract requires of a request's page list until its status completes. A null hook
// makes the dstorage path keep its named refusal rather than touch a page table it cannot see; a GPU-free test replaces
// the hook, and xmem.cpp fills it in for the runtime (the same shape as the slot-31 hook above).
using ResolvePhysicalPageFn = std::uint8_t* (*)(std::uint64_t page_number);
inline ResolvePhysicalPageFn resolve_physical_page_fn = nullptr;

// ---- The physical-page destination write (port/shims/dstorage.cpp, docs/peer_port_streaming.md section 13) ----------
//
// A console page-list request's destination is a list of 64 KiB physical pages: the console's DMA writes the frames, so
// every title mapping of a frame sees the bytes. Here a frame is a pagefile-section page with exactly one backing view
// (docs/page_resolver.md section 3), so writing the backing is the delivery and every mapping already sees it. What the
// backing write cannot do is trip a host guard the page-watch tracker armed on a title mapping of that page: a
// PAGE_GUARD is per view (docs/card_copies.md), and [title_memory_model.md] section 3.4 item 4 measured that the layer's
// dstorage writes go through the backing view, which no title-VA guard sees. The peers answer the same host problem by
// recording the write at the address the frame is mapped at (Five Star Recomp's XMemPhysicalMemory.WriteFrames invokes
// its write observer for each written frame's last mapped address, and its device marks the textures there stale); this
// hook is that answer in this tree's structures. The write goes into the pages, and every armed page-watch range that
// maps one of them is written through and records its written 4 KiB pages, exactly as a guarded store would leave them.
// So the tracker's next poll answers `changed` and the plane refresh re-uploads a streamed texture instead of keeping
// stale bytes (docs/peer_port_movie.md section 8; the gap page_resolver.md section 6 named as its limit).
//
// All-or-nothing: every span's page is located and committed before the first byte moves, so a page with no live backing
// refuses the whole write with `failed_page` set and no page changed. Bounded: the request path's page plan holds at most
// 32 spans and this hook accepts at most 64; a span lies inside one 64 KiB page, so a span is not a page list and the
// console's page-number rule (0 = unmapped) is already resolved by the caller's plan. A null hook keeps the dstorage
// shim's pre-port path (the resolver scatter of docs/page_resolver.md). A GPU-free test replaces the hook and xmem.cpp
// fills it in for the runtime (the shape of the two hooks above).
struct PhysicalPageWrite {
    std::uint64_t page = 0;    // the page number, a live 64 KiB physical page
    std::uint32_t offset = 0;  // bytes into that page (below 64 KiB)
    std::uint32_t bytes = 0;   // bytes written at that offset (the range stays inside the page)
};

// What one write did. `watch_views` counts the armed title mappings the bytes were repeated through and `watch_pages` the
// 4 KiB pages the tracker recorded; both stay 0 when no page-watch range maps a written page.
struct PhysicalPageWriteStats {
    std::uint32_t spans = 0;
    std::uint64_t bytes = 0;
    std::uint32_t watch_views = 0;
    std::uint32_t watch_pages = 0;
};

// Writes the spans in `data` order into their pages. False with `*failed_page` naming the first page that is not live
// (nothing written), or with `*failed_page` left 0 for a malformed input (null spans or data, more than 64 spans, a span
// outside its page).
using WritePhysicalPagesFn = bool (*)(const PhysicalPageWrite* spans, std::size_t count, const std::uint8_t* data,
                                      PhysicalPageWriteStats* stats, std::uint64_t* failed_page);
inline WritePhysicalPagesFn write_physical_pages = nullptr;

// The guard-page write tracker (docs/card_copies.md). The layer keeps a GPU-visible mirror of the title's CPU
// descriptor-heap bytes and can only tell whether the mirror still matches them by comparing all of them - a
// measured 3.4-4.4 ms pass over the 39.8 MB heap per submission on the page that first measured it, and 8.4-9.5 ms per
// refresh in this slice's A/B boot (docs/card_copies.md section 2). The OS's own
// write watch cannot answer for that memory: the measured heap is pagefile-section views and GetWriteWatch returns
// ERROR_INVALID_PARAMETER for them (measured, docs/card_copies.md section 2). So the tracker uses the peers' documented
// mechanism instead - a PAGE_GUARD on every 64 KiB page of a watched range. The first access to a guarded page raises
// EXCEPTION_GUARD_PAGE and the system clears that page's guard; the handler records: a write means the mirror is stale,
// a read (the layer's own scan) means only that the page must be guarded again. The change signal is a page, not a
// byte, and it is a lower bound on what changed - a range a poll reports unchanged has had no write since the previous
// poll, which is exactly the condition a mirror refresh needs.
//
// The hooks are function pointers filled in by xmem.cpp (the same shape as the page-mapping hooks above), so a GPU-free
// binary that includes this header but links no xmem gets null hooks and simply keeps today's path.
enum class WriteWatchPoll : std::uint8_t {
    unavailable = 0,  // no range is armed, a page could not be armed, or the trip record overflowed: full work needed
    unchanged = 1,    // no watched page was written since the previous poll
    changed = 2,      // at least one watched page was written since the previous poll
};

// Guards every 64 KiB page of [address, address + bytes). True when every page is now guarded, false with nothing left
// armed when any page cannot be (not committed, not writable, or a guard call fails): the caller must then keep doing
// the full work for that range. `address` and `bytes` are rounded down/up to 64 KiB.
using PageWatchArmFn = bool (*)(const void* address, std::size_t bytes);
// Opt-in alias-expanding arm. In addition to the requested range, this guards every live xmem view of each physical page
// mapped in it; map/unmap changes refresh that alias set. Capacity or protection failures refuse the arm, and a failed
// live refresh makes the shared poll unavailable until that owner is forgotten, so callers must use their full compare.
using PageWatchArmAliasesFn = bool (*)(const void* address, std::size_t bytes);
// PALMETTO_XMEM_ALIAS_WATCH uses the same unset/empty/0-off, any other non-empty-on convention as the runtime switches.
inline bool page_watch_alias_switch_on(const char* value) { return value && *value && *value != '0'; }
// Stops watching the range whose start is `address`; restores the protection of every page it still holds.
using PageWatchForgetFn = void (*)(const void* address);
// The verdict for all armed ranges, and the re-arm of the pages a trip took out of the guard state. Called once per
// submission before the work the verdict gates.
using PageWatchPollFn = WriteWatchPoll (*)();
// Re-arms the pages a trip took out of the guard state without touching the change flag: called after the full work
// that the verdict let run, because that work's own reads of the title bytes trip every guard.
using PageWatchRearmFn = void (*)();
// Suspends and resumes the guard state around the full work: a full scan of an armed heap costs one exception per
// 4 KiB page (measured ~35 ms for 39.8 MB, docs/card_copies.md section 2), so the caller that must scan takes the
// guards off first. A write that lands inside the suspended window is not recorded - the same race the refresh has
// with a title writing descriptors for work already in flight (docs/page_address_space.md section 5), and the reason
// an enabled gate also forces a periodic full refresh.
using PageWatchSuspendFn = void (*)();
using PageWatchResumeFn = void (*)();
// Bounded diagnostic counters for the boot's report: guard exceptions recorded as writes and as reads-or-executes
// since the process started, and the 4 KiB pages currently guarded.
using PageWatchCountFn = std::uint64_t (*)();
inline PageWatchArmFn page_watch_arm = nullptr;
inline PageWatchArmAliasesFn page_watch_arm_aliases = nullptr;
inline PageWatchForgetFn page_watch_forget = nullptr;
inline PageWatchPollFn page_watch_poll = nullptr;
inline PageWatchRearmFn page_watch_rearm = nullptr;
inline PageWatchSuspendFn page_watch_suspend = nullptr;
inline PageWatchResumeFn page_watch_resume = nullptr;
inline PageWatchCountFn page_watch_write_trips = nullptr;
inline PageWatchCountFn page_watch_read_trips = nullptr;
inline PageWatchCountFn page_watch_pages = nullptr;

// ---- Native xmem write-fault watch (opt-in, synthetic readiness only) ---------------------------------------------
//
// The first-touch handler above commits an uncommitted section page. It deliberately does not consume a later write
// fault on a committed PAGE_READONLY page. This separate opt-in arm can protect a bounded, committed xmem range as
// PAGE_READONLY, retry a user-mode write after changing only its 64 KiB view back to PAGE_READWRITE, and advance a
// process-wide shadow epoch. It does not intercept kernel writes such as ReadFile, GPU writes, or aliases created after
// arm: those conditions refuse/invalidate the watch so a caller must do a full compare. No device shadow consumer is
// wired to this hook yet. The process switch only permits an explicit caller to arm it; it never arms title memory by
// itself. Unset/off preserves the current path.
//
// PALMETTO_XMEM_NATIVE_WRITE_WATCH accepts on/1/yes/true (case-insensitive); every other value is off. The test setter
// overrides the process parse only in the xmem test seam.
enum class NativeWriteWatchMode : std::uint8_t { off = 0, on = 1 };
struct NativeWriteWatchPlan {
    NativeWriteWatchMode mode = NativeWriteWatchMode::off;
    bool enabled() const { return mode == NativeWriteWatchMode::on; }
};
NativeWriteWatchPlan native_write_watch_plan_from(const char* value);
NativeWriteWatchPlan native_write_watch_plan();
NativeWriteWatchPlan set_native_write_watch_plan(NativeWriteWatchPlan plan);

enum class NativeWriteWatchArmResult : std::uint8_t {
    armed = 0,
    disabled,
    invalid_range,
    too_many_pages,
    not_xmem_mapped,
    uncommitted_page,
    unsupported_protection,
    alias_present,
    owner_limit,
    overlap,
    allocation_failed,
    protect_failed,
    already_armed,
    owner_unavailable,
};
const char* native_write_watch_arm_name(NativeWriteWatchArmResult result);
NativeWriteWatchArmResult page_write_fault_arm(const void* address, std::size_t bytes);
void page_write_fault_forget(const void* address);
// A changed poll means the title bytes no longer match a cached shadow. Overflow, a remap, or a handler refusal is
// unavailable and requires a full compare. Poll re-protects pages whose write fault was successfully retried.
WriteWatchPoll page_write_fault_poll();
// Monotonic write-fault/backing-write invalidation counter. The VEH advances it before a faulting store resumes, so it
// is not a linearizable snapshot/sequence lock; a concurrent shadow copy still needs synchronization or a periodic full
// compare.
std::uint64_t page_write_fault_epoch();
std::uint64_t page_write_fault_retries();
std::uint64_t page_write_fault_lock_refusals();
std::uint64_t page_write_fault_active_pages();
// Test-only seam: hold/release the mapping/fault SRW lock on the calling thread to prove a fault handler's retry bound.
bool page_write_fault_test_lock(bool hold);

// The measured console page batch: a batch is 24 bytes {UINT64 destination; UINT32 range count; const PageRange*
// ranges} and a range is 12 bytes {UINT32 kind, start, count} (our copy of the retail executable's builder stores them
// at those strides, game+0xf2c709 / game+0xf2c6c4). Kind 0 maps pool pages start, start + 1, ... at the destination
// pages one after another; 1 maps pool page `start` at every destination page; 2 unmaps the destination pages; 3
// leaves them as they are. The proxy decodes this, the hook does the page mapping, and the tests share the layout here.
struct PageRange {
    std::uint32_t kind, start, count;
};
struct PageBatch {
    std::uint64_t destination;
    std::uint32_t count;
    const PageRange* ranges;
};
static_assert(sizeof(PageRange) == 12 && sizeof(PageBatch) == 24, "the measured console page batch layout");

// ---- PALMETTO_GPU_VIEW_POPULATE: the pure implementation ---------------------------------------------------------
//
// The switch parse, the dirty-range table and the head hash are inline here so a GPU-free test binary (and the device
// binary, which links no xmem.cpp) shares the one definition. The runtime's page-write hook and plan storage are in
// port/shims/xmem.cpp.

namespace gpu_view_populate_detail {

inline bool ascii_equal(const char* text, const char* word) {
    if (!text || !word) return false;
    for (; *word; ++text, ++word) {
        char left = *text;
        if (left >= 'A' && left <= 'Z') left = char(left - 'A' + 'a');
        if (left != *word) return false;
    }
    return *text == '\0';
}

inline int ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c; }

// One number at `at`: decimal or 0x hex, must end at ':' or the end of the text. Advances `at` past the number (not the
// delimiter); false, with `at` unchanged, when there is no digits-only number there.
inline bool number(const char*& at, std::uint64_t& out) {
    const char* cursor = at;
    std::uint64_t value = 0;
    bool any = false;
    if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X')) {
        cursor += 2;
        while (true) {
            const char c = *cursor;
            int digit = -1;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            if (digit < 0) break;
            value = (value << 4) | static_cast<std::uint64_t>(digit);
            any = true;
            ++cursor;
        }
    } else {
        while (*cursor >= '0' && *cursor <= '9') {
            value = value * 10 + static_cast<std::uint64_t>(*cursor - '0');
            any = true;
            ++cursor;
        }
    }
    if (!any || (*cursor != '\0' && *cursor != ':')) return false;
    out = value;
    at = cursor;
    return true;
}

}  // namespace gpu_view_populate_detail

inline GpuViewPopulatePlan gpu_view_populate_plan_from(const char* value) {
    GpuViewPopulatePlan plan;
    using gpu_view_populate_detail::ascii_equal;
    using gpu_view_populate_detail::number;
    if (!value || !*value) return plan;
    // The mode word is the text before the first ':' (or the whole value). Only the documented on words enable it.
    const char* colon = value;
    while (*colon && *colon != ':') ++colon;
    char word[8] = {};
    const std::size_t length = static_cast<std::size_t>(colon - value);
    if (length < sizeof(word)) {
        for (std::size_t i = 0; i < length; ++i) word[i] = static_cast<char>(gpu_view_populate_detail::ascii_lower(value[i]));
    }
    const bool on = ascii_equal(word, "on") || ascii_equal(word, "1") || ascii_equal(word, "yes") ||
                    ascii_equal(word, "true");
    if (!on) return plan;
    plan.mode = GpuViewPopulateMode::on;
    const char* at = colon;
    std::uint64_t parsed = 0;
    if (*at == ':') {
        ++at;
        if (number(at, parsed) && parsed > 0) plan.max_textures = static_cast<std::uint32_t>(parsed);
        if (*at == ':') {
            ++at;
            if (number(at, parsed) && parsed > 0) plan.max_bytes = parsed;
        }
    }
    return plan;
}

inline GpuViewDirtyTable::Arm GpuViewDirtyTable::arm(std::uint64_t cpu_va, std::uint64_t bytes) {
    if (!cpu_va || !bytes || cpu_va > UINT64_MAX - bytes) return Arm::invalid;
    for (std::size_t i = 0; i < count_; ++i) {
        if (spans_[i].base == cpu_va && spans_[i].size == bytes) return Arm::already;
    }
    if (count_ == max_spans) return Arm::full;
    spans_[count_].base = cpu_va;
    spans_[count_].size = bytes;
    spans_[count_].dirty = false;
    ++count_;
    return Arm::armed;
}

inline bool GpuViewDirtyTable::forget(std::uint64_t cpu_va) {
    for (std::size_t i = 0; i < count_; ++i) {
        if (spans_[i].base != cpu_va) continue;
        spans_[i] = spans_[count_ - 1];
        spans_[count_ - 1] = Span{};
        --count_;
        return true;
    }
    return false;
}

inline std::size_t GpuViewDirtyTable::mark(std::uint64_t address, std::uint64_t bytes) {
    if (!address || !bytes || address > UINT64_MAX - bytes) return 0;
    std::size_t marked = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        Span& span = spans_[i];
        // [address, address + bytes) intersects [base, base + size), without overflowing either.
        const bool intersects = (address >= span.base)
                                    ? address - span.base < span.size
                                    : span.base - address < bytes;
        if (!intersects || span.dirty) continue;
        span.dirty = true;
        ++marked;
    }
    marks_ += marked;
    return marked;
}

inline std::size_t GpuViewDirtyTable::span_at(std::uint64_t address) const {
    for (std::size_t i = 0; i < count_; ++i) {
        if (address >= spans_[i].base && address - spans_[i].base < spans_[i].size) return i;
    }
    return npos;
}

inline std::size_t GpuViewDirtyTable::index_of(std::uint64_t cpu_va) const {
    for (std::size_t i = 0; i < count_; ++i) {
        if (spans_[i].base == cpu_va) return i;
    }
    return npos;
}

inline bool GpuViewDirtyTable::mark_span(std::size_t index) {
    if (index >= count_ || spans_[index].dirty) return false;
    spans_[index].dirty = true;
    ++marks_;
    return true;
}

inline std::size_t GpuViewDirtyTable::mark_all() {
    std::size_t marked = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        if (spans_[i].dirty) continue;
        spans_[i].dirty = true;
        ++marked;
    }
    marks_ += marked;
    return marked;
}

inline bool GpuViewDirtyTable::take(std::uint64_t cpu_va) {
    for (std::size_t i = 0; i < count_; ++i) {
        if (spans_[i].base != cpu_va) continue;
        const bool was_dirty = spans_[i].dirty;
        spans_[i].dirty = false;
        return was_dirty;
    }
    return false;
}

inline bool GpuViewDirtyTable::dirty(std::uint64_t cpu_va) const {
    const std::size_t index = index_of(cpu_va);
    return index != npos && spans_[index].dirty;
}

inline void GpuViewDirtyTable::clear() {
    for (std::size_t i = 0; i < max_spans; ++i) spans_[i] = Span{};
    count_ = 0;
    marks_ = 0;
}

}  // namespace rt::xmem
