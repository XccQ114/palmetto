// Round-22 frontier instruments for the first menus push (F-01 / media-UI present keys).
//
// Two opt-in diagnostic redirects, both inert unless their exact environment switch is "1":
//
//   PALMETTO_TITLE_OUTRECORD_STATE2=1
//     The session-3 completion dispatch at RVA 0x402E8A0 checks its engine out record's state at +0xac
//     (docs/decomp_stage.md 15.3-15.6). The measured out records all read state 0, so the dispatch takes the
//     re-register path (0x402D010) and the state-2 completion path (0x402E050 -> 0x4043390) never runs. This is the
//     bounded one-byte conditional redirect the section 15.6 falsifier asks for: at RVA 0x402E987 the `je +0x24`
//     (0x74 0x24) becomes `jmp +0x24` (0xEB 0x24) after the `cmp dword ptr [rdi+0xac], 2` at RVA 0x402E980, so an
//     engine out record that reads 0 still takes the state-2 completion branch. The site is validated byte-for-byte
//     before the write; a different image refuses by name. This is a diagnostic, not console-faithful behavior.
//
//   PALMETTO_TITLE_PRESENT_KEYS=1
//     The boot-media/UI present body at image+0x22185A0 exits unless both present-pass keys read 1: image+0x71B90AD
//     (frame-request flag) and image+0x71B90AC (present-side setter flag). Their only common producer is the type-0x24
//     app-state callback path, which measured boots never exercised (docs/decomp_first_ui.md section 11). This writer
//     forces both one-byte flags to 1 on a bounded interval (default 2 ms) for the process lifetime, so the body's
//     present pass can be measured without synthesizing a title event. It writes only those two bytes.
//
// The header is pure data/decision logic so it can be tested without mapping the title; main.cpp performs the
// VirtualProtect/patch and starts the writer thread.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace palmetto::title_frontier {

// The exact-value parser used by both switches: only the literal string "1" enables a path.
inline bool switch_enabled(const char* value) noexcept {
    return value && value[0] == '1' && value[1] == '\0';
}

// The measured completion-dispatch site (image-relative RVAs).
inline constexpr std::uint32_t kOutrecordCompareRva = 0x402E980u;
inline constexpr std::uint32_t kOutrecordBranchRva = 0x402E987u;
inline constexpr std::uint8_t kOutrecordBranchOriginal = 0x74u;  // je rel8
inline constexpr std::uint8_t kOutrecordBranchPatched = 0xEBu;   // jmp rel8
inline constexpr std::uint8_t kOutrecordBytes[9] = {0x83, 0xBF, 0xAC, 0x00, 0x00, 0x00, 0x02, 0x74, 0x24};
inline constexpr std::size_t kOutrecordBytesCount = sizeof(kOutrecordBytes);

// The two media/UI present-pass key bytes (image-relative RVAs).
inline constexpr std::uint32_t kPresentKeyRvas[2] = {0x71B90ADu, 0x71B90ACu};
inline constexpr std::uint32_t kPresentKeyWriteIntervalMs = 2u;
// A bounded burst, not a permanent override: 300 writes at 2 ms = 0.6 s. The first arm that forced the keys every 2 ms for
// the whole run made the body take its present pass but then froze presentation (presents/submits stopped at 1323/2646).
// The burst only triggers the pass; the title's own state machine clears the keys afterwards.
inline constexpr std::uint32_t kPresentKeyMaxWrites = 300u;

// The session-3 loading record's slot-4 completion dword (docs/decomp_stage.md 15.4-15.5; docs/decomp_first_ui.md
// section 17: the frame thread's 33 ms poll 0x21B7070 checks 0x41E8C0 on image+0x78ACB20, and nothing measured writes
// it). PALMETTO_TITLE_SESSION3_COMPLETE=1 writes 1 there on a bounded interval, which is the direct diagnostic for the
// post-session-3/menu path: session 3 -> 4, media start 0x1D24C80, and the frame pump that can issue the first movie/
// UI draw (docs/decomp_first_ui.md sections 14-18; T12 analysis).
inline constexpr std::uint32_t kSession3CompletionRva = 0x78ACB20u;
inline constexpr std::uint32_t kSession3CompletionValue = 1u;
inline constexpr std::uint32_t kSession3CompletionIntervalMs = 100u;
inline constexpr std::uint32_t kSession3CompletionMaxWrites = 2400u;  // 240 s at 100 ms

// Preconditions learned from the first unlocked arms: forcing either instrument from process start disturbs the title's
// early boot (the present-key arm stayed at init 1 / loading 0 / session 0 for 180 s, and the always-on completion
// writer stopped the title at an illegal instruction). Both writers therefore wait for the title's own measured gate
// first: the boot-media gate byte reaches 2 (stage 2 prepared) before the present-pass keys are forced, and the
// session state word reads 3 (the session-3 poll is running) before the record completion dword is forced.
inline constexpr std::uint32_t kBootMediaGateRva = 0x71B9048u;    // byte: 2 = the boot-media stage the stage-2 wait wants
inline constexpr std::uint8_t kBootMediaGateReady = 2u;
inline constexpr std::uint32_t kSessionStateRva = 0x98F828Cu;     // dword: the title's session state (3 = session-3 poll)
inline constexpr std::uint32_t kSessionStateThree = 3u;
inline constexpr std::uint32_t kInitStateRva = 0x7446510u;       // dword: 0..6, 2 = stage 2 prepared, 3 = stage 3 running
inline constexpr std::uint32_t kInitStateStage2 = 2u;
inline constexpr std::uint32_t kInitStateStage3 = 3u;   // stage 3 running (the media/UI present window)

struct SiteCheck {
    bool ok = false;
    const char* reason = "";
};

// True when the image-relative bytes at the dispatch site are exactly the measured ones. `image` must point at the
// mapped image base and `image_size` is SizeOfImage; the check never reads past image_size.
inline SiteCheck check_outrecord_site(const std::uint8_t* image, std::size_t image_size) noexcept {
    if (!image || image_size < kOutrecordCompareRva + kOutrecordBytesCount) return {false, "image too small"};
    const std::uint8_t* site = image + kOutrecordCompareRva;
    for (std::size_t i = 0; i < kOutrecordBytesCount; ++i)
        if (site[i] != kOutrecordBytes[i]) return {false, "dispatch site bytes differ"};
    return {true, ""};
}

// Writes the patched branch byte only after the site check passes. Returns the check result.
inline SiteCheck patch_outrecord_state2(std::uint8_t* image, std::size_t image_size, std::uint8_t* branch_byte) noexcept {
    const SiteCheck check = check_outrecord_site(image, image_size);
    if (!check.ok) return check;
    *branch_byte = kOutrecordBranchPatched;
    return check;
}

// Sets both present-pass key bytes to 1. Pure byte writes; no allocation, no I/O.
inline void force_present_keys(std::uint8_t* image) noexcept {
    for (const std::uint32_t rva : kPresentKeyRvas) image[rva] = 1;
}

// Writes the slot-4 completion dword the session-3 poll reads. Returns false when the RVA cannot hold a u32 inside
// image_size (the caller still validates the mapped image first).
inline bool write_session3_completion(std::uint8_t* image, std::size_t image_size) noexcept {
    if (!image || image_size < kSession3CompletionRva + sizeof(std::uint32_t)) return false;
    auto* slot = reinterpret_cast<std::uint32_t*>(image + kSession3CompletionRva);
    *slot = kSession3CompletionValue;
    return true;
}

// True when the title is past the stage-2 wait for the media handshake: the boot-media gate byte reads 2 and the
// session state is non-zero (the stage-3 window has begun). Forcing the keys at gate==2 alone still stalled the boot at
// init 1 in the first gated arm, so the writer waits for both.
inline bool present_keys_ready(const std::uint8_t* image, std::size_t image_size) noexcept {
    if (!image || image_size <= kBootMediaGateRva || image[kBootMediaGateRva] != kBootMediaGateReady) return false;
    if (image_size < kSessionStateRva + sizeof(std::uint32_t) || image_size < kInitStateRva + sizeof(std::uint32_t))
        return false;
    // Stage 3 (init == 3) is required: forcing the keys at stage 2/session 1 froze the loading tick and held the title in
    // session 1. The keys only matter for the media/UI present body, which runs in the stage-3 window.
    const bool stage3 = *reinterpret_cast<const std::uint32_t*>(image + kInitStateRva) >= kInitStateStage3;
    const bool session = *reinterpret_cast<const std::uint32_t*>(image + kSessionStateRva) != 0;
    return stage3 && session;
}

// True when the title has reached stage 2 (init state >= 2); the completion writer waits for this: writing the
// completion dword during init 1 disturbed early boot, while writing it from stage 2 on matches the old arm that reached
// session 13.
inline bool session3_ready(const std::uint8_t* image, std::size_t image_size) noexcept {
    if (!image || image_size < kInitStateRva + sizeof(std::uint32_t)) return false;
    return *reinterpret_cast<const std::uint32_t*>(image + kInitStateRva) >= kInitStateStage2;
}


// PALMETTO_TITLE_BOOTMEDIA_OPEN=1: write bit 0 of the boot-media event byte image+0x75DF0D8 once the boot-media gate
// reads 2. This is the *producer* side of the present handshake instead of the forced consumer keys: the handler
// 0x247B500 normally sets this byte on event type 0x24 (the PLM app-state callback producer is unresolved statically;
// measured boots never deliver it). With the bit set, the title's own media tick 0x24846D0 calls opener 0x2484A90 ->
// 0x2218900/0x2218910, which sets the present handshake AC (image+0x71B90AC) and lets the body take its real present
// pass, with the title's own frame-consumption side clearing it again (docs/decomp_stage.md 6 milestone 6 and
// docs/decomp_first_ui.md sections 11/17). A diagnostic, not console-faithful behavior: it synthesizes the missing
// app-state edge rather than delivering the event.
inline constexpr std::uint32_t kBootMediaEventByteRva = 0x75DF0D8u;
inline constexpr std::uint8_t kBootMediaEventOpenValue = 1u;
inline constexpr std::uint32_t kBootMediaEventPollMs = 100u;
inline constexpr std::uint32_t kBootMediaEventMaxWaitTicks = 2400u;
// The first producer arm opened AC once, the title consumed the frame, and the boot-media gate changed 0x2 -> 0x20 with
// AC cleared and presentation stopped after one pass. Re-assert the event edge every 100 ms (the media module may clear it
// on its teardown event type 0x25) so the title's own tick can reopen AC each frame; bounded like the other writers.
inline constexpr std::uint32_t kBootMediaEventReassertMs = 100u;
inline constexpr std::uint32_t kBootMediaEventReassertMax = 2400u;

// True when the boot-media gate reads 2 and stage 3 is running. The first producer arm wrote the event byte at gate==2
// (4 s) and the title then never left init 2 / session 0 (presents 1, body ticking but the frame loop stalled); the
// event must be synthesized in the stage-3/menu window instead.
inline bool bootmedia_open_ready(const std::uint8_t* image, std::size_t image_size) noexcept {
    if (!image || image_size <= kBootMediaGateRva || image[kBootMediaGateRva] != kBootMediaGateReady) return false;
    if (image_size < kInitStateRva + sizeof(std::uint32_t)) return false;
    return *reinterpret_cast<const std::uint32_t*>(image + kInitStateRva) >= kInitStateStage3;
}

// Set bit 0 of the event byte; returns true when the byte changed. Only bytes inside a non-null image are touched.
inline bool open_bootmedia_event(std::uint8_t* image, std::size_t image_size) noexcept {
    if (!image || image_size <= kBootMediaEventByteRva) return false;
    std::uint8_t& event_byte = image[kBootMediaEventByteRva];
    const bool changed = (event_byte & kBootMediaEventOpenValue) == 0;
    event_byte = static_cast<std::uint8_t>(event_byte | kBootMediaEventOpenValue);
    return changed;
}


// PALMETTO_TITLE_FRAME_REQUEST=1: the last missing producer edge for the media/UI present body. With
// PALMETTO_TITLE_BOOTMEDIA_OPEN=1 the title's own tick opens the present handshake (AC image+0x71B90AC = 1, measured),
// but the body still exits on the frame-request flag AD image+0x71B90AD == 0 because the request ring never got its
// state-2 media item (docs/decomp_first_ui.md sections 11/17). This writer sets only AD (the title's own present side
// clears it after each frame at 0x2218689) while AC stays title-owned, so the body runs its real present pass per tick
// instead of having both keys forced. Requires init>=3, session!=0 and AC already 1.
inline constexpr std::uint32_t kFrameRequestRva = kPresentKeyRvas[0];  // image+0x71B90AD
inline constexpr std::uint32_t kFrameRequestIntervalMs = 2u;
inline constexpr std::uint32_t kFrameRequestMaxWrites = 120000u;  // 240 s at 2 ms

// True when the frame-request writer may run: stage 3, a session, and the title's own present handshake is open.
inline bool frame_request_ready(const std::uint8_t* image, std::size_t image_size) noexcept {
    if (!image || image_size <= kBootMediaGateRva || image[kBootMediaGateRva] != kBootMediaGateReady) return false;
    if (image_size < kInitStateRva + sizeof(std::uint32_t) || image_size < kSessionStateRva + sizeof(std::uint32_t))
        return false;
    const bool stage3 = *reinterpret_cast<const std::uint32_t*>(image + kInitStateRva) >= kInitStateStage3;
    const bool session = *reinterpret_cast<const std::uint32_t*>(image + kSessionStateRva) != 0;
    return stage3 && session && image[kPresentKeyRvas[1]] == 1;  // AC open by the title
}

inline bool set_frame_request(std::uint8_t* image, std::size_t image_size) noexcept {
    if (!image || image_size <= kFrameRequestRva) return false;
    image[kFrameRequestRva] = 1;
    return true;
}

// --------------------------------------------------------------------------------------------------------------------
// PALMETTO_TITLE_SUBSCRIBER_START=1 (round-22 F): dispatch the loading manager's queued subscriber starts.
//
// The measured chain (all RVAs are image-relative; docs/decomp_first_ui.md section 20.32 and docs/decomp_stage.md
// sections 11.4 and 14.4 carry the evidence):
//
//   loading update 0x2257700 -> streaming manager tick 0x14EABB0: it loads the manager object address image+0x7455F40
//   into rbx/rcx (0x14EABD7, 0x14EABDE, 0x14EABF9) and calls the manager's vtable slot +0xE8 with that address as
//   'this' (0x14EACDF). The +0xE8 method's body at 0xCAB0F0 keeps it in rsi and reaches
//   'lea rcx,[rsi+0x9FC30]' (0xCAB13E) = the manager's loading-operation container, then calls 0x31F670 on it.
//   0x31F670 -> 0x51D9800 iterates the container's record array ([container+0x20], u16 count at +0x28, 0x10-byte
//   records, object pointer at record+8) -> 0x51D98F0 requires object vtable+0x30 == image+0x5926E0 and passes
//   object+0x18 to 0x51D9990 -> 0x51D9990 reads the operation state object at object+0x28 -> 0x31F700 reads the state
//   dword at state+0x10 and, when it is 1, calls state->vtable+0x20, which is the subscriber walk 0x5AB58E0.
//
//   0x5AB58E0 takes that state object as its manager: list pointer at +0x40, u16 queued-start count at +0x48, u16
//   queued-completion count at +0x4a, entries 0x68 bytes; for each start entry it calls the function pointer at
//   entry+0x50 with the entry as 'this' (0x5AB5907..0x5AB591B). The measured entry dispatch is 0x22FDDE0: it reads
//   the subscriber at entry+0, passes entry+8 as the inline event payload and entry+0x24 as the flag, then
//   0x22FE3F0 loads the subscriber vtable and calls slot +0x68. On this image, subscriber vtable image+0x61B2790
//   holds image+0x2355DD0 at +0x68 (the start) and image+0x2355D40 at +0x60 (the completion). So one dispatch of
//   entry+0x50 per queued start is exactly the title's own subscriber start, on the media-tick thread.
//
// This header is pure decision logic over a caller-supplied guarded reader, so the guard/parse path is testable with
// synthetic memory and no title image (port/test/title_frontier_patch_test.cpp).

inline constexpr std::uint32_t kLoadingRecordRva = 0x78AC9C8u;       // the session-3 loading record the start resets
inline constexpr std::uint32_t kSubscriberManagerRva = 0x7455F40u;  // streaming manager object (vtable at +0)
inline constexpr std::uint32_t kSubscriberManagerContainerOffset = 0x9FC30u;  // loading-operation container
inline constexpr std::uint32_t kContainerArrayOffset = 0x20u;       // qword: record array
inline constexpr std::uint32_t kContainerCountOffset = 0x28u;       // u16: record count
inline constexpr std::uint32_t kContainerRecordStride = 0x10u;
inline constexpr std::uint32_t kContainerObjectOffset = 0x08u;      // qword: object pointer inside a record
inline constexpr std::uint32_t kLoadingOpTypeSlot = 0x30u;          // object vtable slot compared with kLoadingOpTypeRva
inline constexpr std::uint32_t kLoadingOpTypeRva = 0x5926E0u;
inline constexpr std::uint32_t kLoadingOpQueuedOffset = 0x3Au;        // byte: 0x51D9950 zero -> the caller skips it
inline constexpr std::uint32_t kLoadingOpStateObjectOffset = 0x28u;  // qword: operation state object
inline constexpr std::uint32_t kLoadingOpStateOffset = 0x10u;        // dword: state; 1 = the walk's pre-state
inline constexpr std::uint32_t kLoadingOpStateWalk = 1u;
inline constexpr std::uint32_t kManagerListOffset = 0x40u;           // qword: 0x68-byte entry array
inline constexpr std::uint32_t kManagerStartCountOffset = 0x48u;     // u16: queued starts
inline constexpr std::uint32_t kManagerCompletionCountOffset = 0x4Au;  // u16: queued completions
inline constexpr std::uint32_t kSubscriberEntrySize = 0x68u;
inline constexpr std::uint32_t kSubscriberEntryDispatchOffset = 0x50u;
inline constexpr std::uint32_t kSubscriberEntryPayloadOffset = 0x08u;
inline constexpr std::uint32_t kSubscriberEntryFlagOffset = 0x24u;
inline constexpr std::uint32_t kSubscriberEntryDispatchRva = 0x22FDDE0u;  // measured entry dispatch (docs 11.3 stack)
inline constexpr std::uint32_t kSubscriberVtableStartSlot = 0x68u;
inline constexpr std::uint32_t kSubscriberStartRva = 0x2355DD0u;
inline constexpr unsigned kMaxContainerRecords = 64u;
inline constexpr unsigned kMaxSubscriberStarts = 64u;

// The measured app-state-delivery witness: the session word reads 3 only after the app-state change on the title
// thread (docs/decomp_first_ui.md section 20.22; the loading word reaches 2 about two seconds earlier). The switch is
// installed as a second call after pump_tick in the media-tick trampoline, so this condition only makes that ordering
// robust; the loading word gate named by the switch is still required.
inline constexpr std::uint32_t kSessionStateAppStateDelivered = 3u;

// The loading word (image+0x7453ED0) must name a running load: 0 = idle, 1 = subsystem initialised, 2..5 = a load.
inline constexpr std::uint32_t kLoadingWordRva = 0x7453ED0u;
inline constexpr std::uint32_t kLoadingWordReady = 2u;


struct MemoryReader {
    void* context = nullptr;
    bool (*read)(void* context, std::uintptr_t address, void* out, std::size_t size) noexcept = nullptr;
};

// Image-relative RVAs used by the discovery path. The default shape is this image; the test passes a small synthetic
// shape so a guard test never allocates a 120 MB fake image.
struct SubscriberStartShape {
    std::uint32_t loading_word_rva = kLoadingWordRva;
    std::uint32_t session_word_rva = kSessionStateRva;
    std::uint32_t manager_rva = kSubscriberManagerRva;
    std::uint32_t container_offset = kSubscriberManagerContainerOffset;
    std::uint32_t loading_op_type_rva = kLoadingOpTypeRva;
    std::uint32_t entry_dispatch_rva = kSubscriberEntryDispatchRva;
    std::uint32_t subscriber_start_rva = kSubscriberStartRva;
};

inline constexpr SubscriberStartShape kSubscriberStartShape{};

struct SubscriberStartCall {
    std::uintptr_t entry = 0;       // the dispatch thunk's 'this' (list entry base)
    std::uintptr_t subscriber = 0;  // entry+0
    std::uintptr_t vtable = 0;      // subscriber+0, must be inside the image
    std::uintptr_t start = 0;       // vtable+0x68, must equal image+kSubscriberStartRva
    std::uintptr_t dispatch = 0;    // entry+0x50, must equal image+kSubscriberEntryDispatchRva
    std::uint8_t flag = 0;          // entry+0x24
};

struct SubscriberStartPlan {
    bool ok = false;
    const char* reason = "";
    std::uintptr_t manager = 0;   // image+kSubscriberManagerRva
    std::uintptr_t container = 0; // manager+kSubscriberManagerContainerOffset
    unsigned operations = 0;      // operations whose state word was 1
    unsigned starts = 0;          // queued start entries that passed every guard
    SubscriberStartCall calls[kMaxSubscriberStarts]{};
};

inline bool image_contains(const std::uint8_t* image, std::size_t image_size, std::uintptr_t address,
                           std::size_t bytes = 1) noexcept {
    if (!image || bytes > image_size) return false;
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(image);
    if (address < base) return false;
    return address - base <= image_size - bytes;
}

inline bool image_read(const std::uint8_t* image, std::size_t image_size, std::uintptr_t address, void* out,
                       std::size_t bytes) noexcept {
    if (!out || !image_contains(image, image_size, address, bytes)) return false;
    std::memcpy(out, reinterpret_cast<const void*>(address), bytes);
    return true;
}

inline bool image_u8(const std::uint8_t* image, std::size_t image_size, std::uintptr_t address,
                     std::uint8_t& value) noexcept {
    return image_read(image, image_size, address, &value, sizeof value);
}

inline bool image_u16(const std::uint8_t* image, std::size_t image_size, std::uintptr_t address,
                      std::uint16_t& value) noexcept {
    return image_read(image, image_size, address, &value, sizeof value);
}

inline bool image_u32(const std::uint8_t* image, std::size_t image_size, std::uintptr_t address,
                      std::uint32_t& value) noexcept {
    return image_read(image, image_size, address, &value, sizeof value);
}

inline bool image_u64(const std::uint8_t* image, std::size_t image_size, std::uintptr_t address,
                      std::uint64_t& value) noexcept {
    return image_read(image, image_size, address, &value, sizeof value);
}

inline bool image_add(const std::uint8_t* image, std::size_t image_size, std::uintptr_t base,
                      std::uint64_t offset, std::uintptr_t& out) noexcept {
    (void)image;
    (void)image_size;
    if (base > static_cast<std::uintptr_t>(~static_cast<std::uintptr_t>(0)) - static_cast<std::uintptr_t>(offset))
        return false;
    out = base + static_cast<std::uintptr_t>(offset);
    return true;
}

inline bool reader_read(const MemoryReader& reader, std::uintptr_t address, void* out, std::size_t bytes) noexcept {
    if (!reader.read || !out || bytes == 0 || address == 0) return false;
    return reader.read(reader.context, address, out, bytes);
}

inline bool reader_u8(const MemoryReader& reader, std::uintptr_t address, std::uint8_t& value) noexcept {
    return reader_read(reader, address, &value, sizeof value);
}

inline bool reader_u16(const MemoryReader& reader, std::uintptr_t address, std::uint16_t& value) noexcept {
    return reader_read(reader, address, &value, sizeof value);
}

inline bool reader_u32(const MemoryReader& reader, std::uintptr_t address, std::uint32_t& value) noexcept {
    return reader_read(reader, address, &value, sizeof value);
}

inline bool reader_u64(const MemoryReader& reader, std::uintptr_t address, std::uint64_t& value) noexcept {
    return reader_read(reader, address, &value, sizeof value);
}


// True when the two words the switch is gated on read as required: loading word >= 2 (a load is running) and the
// session word >= 3 (the app-state delivery has run on the title thread).
inline bool subscriber_start_ready(const std::uint8_t* image, std::size_t image_size,
                                   const SubscriberStartShape& shape = kSubscriberStartShape) noexcept {
    if (!image) return false;
    std::uint32_t loading = 0;
    std::uint32_t session = 0;
    std::uintptr_t base = reinterpret_cast<std::uintptr_t>(image);
    std::uintptr_t at = 0;
    if (!image_add(image, image_size, base, shape.loading_word_rva, at) ||
        !image_u32(image, image_size, at, loading))
        return false;
    if (!image_add(image, image_size, base, shape.session_word_rva, at) ||
        !image_u32(image, image_size, at, session))
        return false;
    return loading >= kLoadingWordReady && session >= kSessionStateAppStateDelivered;
}

struct SubscriberStartDiscovery {
    bool ok = false;
    const char* reason = "";
    std::uintptr_t manager = 0;
    std::uintptr_t container = 0;
};

// The manager address is a static RVA: image+0x7455F40; the loading-operation container is the manager object's own
// +0x9FC30 member, so both addresses are inside SizeOfImage and are checked before the first read.
inline SubscriberStartDiscovery discover_subscriber_start(const std::uint8_t* image, std::size_t image_size,
                                                          const SubscriberStartShape& shape = kSubscriberStartShape) noexcept {
    SubscriberStartDiscovery found;
    if (!image) {
        found.reason = "no image";
        return found;
    }
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(image);
    std::uintptr_t manager = 0;
    if (!image_add(image, image_size, base, shape.manager_rva, manager) ||
        !image_contains(image, image_size, manager, sizeof(std::uint64_t))) {
        found.reason = "image too small for the streaming manager";
        return found;
    }
    std::uintptr_t container = 0;
    if (!image_add(image, image_size, manager, shape.container_offset, container) ||
        !image_contains(image, image_size, container, kContainerCountOffset + sizeof(std::uint16_t))) {
        found.reason = "image too small for the loading-operation container";
        return found;
    }
    found.ok = true;
    found.manager = manager;
    found.container = container;
    return found;
}


// The bounded discovery and guard path. Every pointer read goes through `reader` (which the runtime implements with
// VirtualQuery + SEH); every pointer is checked against the image or the reader before it is dereferenced, the
// container count and the queued-start count are capped at 64, entries are one 0x68-byte record each, and the
// entry's dispatch thunk, the subscriber's vtable and the vtable's start slot are all checked against the measured
// image RVAs. Any failure is a named refusal and returns ok=false with no calls in the plan.
inline SubscriberStartPlan plan_subscriber_starts(const std::uint8_t* image, std::size_t image_size,
                                                  const MemoryReader& reader,
                                                  const SubscriberStartShape& shape = kSubscriberStartShape) noexcept {
    SubscriberStartPlan plan;
    if (!image) {
        plan.reason = "no image";
        return plan;
    }
    if (!reader.read) {
        plan.reason = "no guarded reader";
        return plan;
    }
    if (!subscriber_start_ready(image, image_size, shape)) {
        plan.reason = "loading/session gate not ready";
        return plan;
    }
    const SubscriberStartDiscovery where = discover_subscriber_start(image, image_size, shape);
    if (!where.ok) {
        plan.reason = where.reason;
        return plan;
    }
    plan.manager = where.manager;
    plan.container = where.container;

    std::uint64_t manager_vtable = 0;
    if (!image_u64(image, image_size, plan.manager, manager_vtable)) {
        plan.reason = "manager vtable unreadable";
        return plan;
    }
    if (manager_vtable == 0) {
        plan.reason = "streaming manager not constructed";
        return plan;
    }
    if (!image_contains(image, image_size, static_cast<std::uintptr_t>(manager_vtable))) {
        plan.reason = "manager vtable outside image";
        return plan;
    }

    std::uintptr_t array_at = 0;
    std::uintptr_t count_at = 0;
    if (!image_add(image, image_size, plan.container, kContainerArrayOffset, array_at) ||
        !image_add(image, image_size, plan.container, kContainerCountOffset, count_at)) {
        plan.reason = "container header out of image";
        return plan;
    }
    std::uint64_t array = 0;
    std::uint16_t count = 0;
    if (!image_u64(image, image_size, array_at, array)) {
        plan.reason = "container array unreadable";
        return plan;
    }
    if (!image_u16(image, image_size, count_at, count)) {
        plan.reason = "container count unreadable";
        return plan;
    }
    if (count == 0) {
        plan.ok = true;
        return plan;  // nothing queued in this manager container
    }
    if (count > kMaxContainerRecords) {
        plan.reason = "container count above 64";
        return plan;
    }
    if (array == 0) {
        plan.reason = "container array null";
        return plan;
    }
    const std::uintptr_t image_base = reinterpret_cast<std::uintptr_t>(image);

    for (unsigned index = 0; index < count; ++index) {
        std::uintptr_t record = 0;
        if (!image_add(image, image_size, static_cast<std::uintptr_t>(array),
                       static_cast<std::uint64_t>(index) * kContainerRecordStride + kContainerObjectOffset, record)) {
            plan.reason = "container record out of range";
            return plan;
        }
        std::uint64_t object = 0;
        if (!reader_u64(reader, record, object)) {
            plan.reason = "container record unreadable";
            return plan;
        }
        if (object == 0) continue;
        std::uintptr_t queued_at = 0;
        std::uint8_t queued = 0;
        if (!image_add(image, image_size, static_cast<std::uintptr_t>(object), kLoadingOpQueuedOffset, queued_at) ||
            !reader_u8(reader, queued_at, queued)) {
            plan.reason = "loading operation queued byte unreadable";
            return plan;
        }
        if (queued == 0) continue;  // 0x51D9950 returns false and the caller skips this operation
        std::uint64_t object_vtable = 0;
        if (!reader_u64(reader, static_cast<std::uintptr_t>(object), object_vtable)) {
            plan.reason = "loading operation vtable unreadable";
            return plan;
        }
        if (!image_contains(image, image_size, static_cast<std::uintptr_t>(object_vtable))) {
            plan.reason = "loading operation vtable outside image";
            return plan;
        }
        std::uint64_t type = 0;
        std::uintptr_t type_at = 0;
        if (!image_add(image, image_size, static_cast<std::uintptr_t>(object_vtable), kLoadingOpTypeSlot, type_at) ||
            !image_u64(image, image_size, type_at, type)) {
            plan.reason = "loading operation type slot unreadable";
            return plan;
        }
        if (type != image_base + shape.loading_op_type_rva) continue;  // another object type in the same container

        std::uintptr_t state_at = 0;
        std::uint64_t state_object = 0;
        if (!image_add(image, image_size, static_cast<std::uintptr_t>(object), kLoadingOpStateObjectOffset,
                       state_at) ||
            !reader_u64(reader, state_at, state_object)) {
            plan.reason = "loading operation state object unreadable";
            return plan;
        }
        if (state_object == 0) continue;
        std::uintptr_t state_word_at = 0;
        std::uint32_t state = 0;
        if (!image_add(image, image_size, static_cast<std::uintptr_t>(state_object), kLoadingOpStateOffset,
                       state_word_at) ||
            !reader_u32(reader, state_word_at, state)) {
            plan.reason = "loading operation state unreadable";
            return plan;
        }
        if (state != kLoadingOpStateWalk) continue;  // only the state the walk's caller dispatches
        ++plan.operations;


        std::uintptr_t list_at = 0;
        std::uintptr_t starts_at = 0;
        std::uintptr_t completions_at = 0;
        std::uint64_t list = 0;
        std::uint16_t starts = 0;
        std::uint16_t completions = 0;
        if (!image_add(image, image_size, static_cast<std::uintptr_t>(state_object), kManagerListOffset, list_at) ||
            !image_add(image, image_size, static_cast<std::uintptr_t>(state_object), kManagerStartCountOffset,
                       starts_at) ||
            !image_add(image, image_size, static_cast<std::uintptr_t>(state_object), kManagerCompletionCountOffset,
                       completions_at) ||
            !reader_u64(reader, list_at, list) || !reader_u16(reader, starts_at, starts) ||
            !reader_u16(reader, completions_at, completions)) {
            plan.reason = "subscriber list header unreadable";
            return plan;
        }
        if (completions > kMaxSubscriberStarts) {
            plan.reason = "subscriber completion count above 64";
            return plan;
        }
        if (starts == 0) continue;
        if (starts > kMaxSubscriberStarts) {
            plan.reason = "subscriber start count above 64";
            return plan;
        }
        if (list == 0) {
            plan.reason = "subscriber list null";
            return plan;
        }

        for (unsigned start_index = 0; start_index < starts; ++start_index) {
            if (plan.starts >= kMaxSubscriberStarts) {
                plan.reason = "subscriber start count above the call cap";
                return plan;
            }
            std::uintptr_t entry = 0;
            if (!image_add(image, image_size, static_cast<std::uintptr_t>(list),
                           static_cast<std::uint64_t>(start_index) * kSubscriberEntrySize, entry)) {
                plan.reason = "subscriber entry out of range";
                return plan;
            }
            // 0x5AB58E0 computes the thunk's this pointer as (list + 0xf + index*0x68) & ~0xf. Only entries whose
            // address equals that aligned pointer are accepted: the measured dispatch 0x22FDDE0 reads the subscriber
            // at this+0, so a different this address would be a different object, and an entry that needs a
            // this-adjusting thunk is refused by name instead of called on a guess.
            const std::uintptr_t walk_this =
                (static_cast<std::uintptr_t>(list) + 0xf + static_cast<std::uintptr_t>(start_index) * kSubscriberEntrySize) &
                ~static_cast<std::uintptr_t>(0xf);
            if (walk_this != entry) {
                plan.reason = "subscriber entry this-address differs from the walk's aligned pointer";
                return plan;
            }
            std::uintptr_t dispatch_at = 0;
            std::uint64_t dispatch = 0;
            if (!image_add(image, image_size, entry, kSubscriberEntryDispatchOffset, dispatch_at) ||
                !reader_u64(reader, dispatch_at, dispatch)) {
                plan.reason = "subscriber entry dispatch unreadable";
                return plan;
            }
            if (dispatch != image_base + shape.entry_dispatch_rva) {
                plan.reason = "subscriber entry dispatch is not the measured thunk";
                return plan;
            }
            std::uint64_t subscriber = 0;
            if (!reader_u64(reader, entry, subscriber)) {
                plan.reason = "subscriber entry unreadable";
                return plan;
            }
            if (subscriber == 0) {
                plan.reason = "subscriber entry has a null subscriber";
                return plan;
            }
            std::uint64_t subscriber_vtable = 0;
            if (!reader_u64(reader, static_cast<std::uintptr_t>(subscriber), subscriber_vtable)) {
                plan.reason = "subscriber vtable unreadable";
                return plan;
            }
            if (!image_contains(image, image_size, static_cast<std::uintptr_t>(subscriber_vtable))) {
                plan.reason = "subscriber vtable outside image";
                return plan;
            }
            std::uintptr_t start_slot_at = 0;
            std::uint64_t start = 0;
            if (!image_add(image, image_size, static_cast<std::uintptr_t>(subscriber_vtable),
                           kSubscriberVtableStartSlot, start_slot_at) ||
                !image_u64(image, image_size, start_slot_at, start)) {
                plan.reason = "subscriber start slot unreadable";
                return plan;
            }
            if (start != image_base + shape.subscriber_start_rva) {
                plan.reason = "subscriber start slot is not the measured start";
                return plan;
            }
            std::uintptr_t flag_at = 0;
            std::uint8_t flag = 0;
            if (!image_add(image, image_size, entry, kSubscriberEntryFlagOffset, flag_at) ||
                !reader_u8(reader, flag_at, flag)) {
                plan.reason = "subscriber entry flag unreadable";
                return plan;
            }
            SubscriberStartCall& call = plan.calls[plan.starts++];
            call.entry = entry;
            call.subscriber = static_cast<std::uintptr_t>(subscriber);
            call.vtable = static_cast<std::uintptr_t>(subscriber_vtable);
            call.start = static_cast<std::uintptr_t>(start);
            call.dispatch = static_cast<std::uintptr_t>(dispatch);
            call.flag = flag;
        }
    }
    plan.ok = true;
    return plan;
}

}  // namespace palmetto::title_frontier
