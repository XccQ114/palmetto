// Pure synthetic tests for the round-22 frontier instruments (port/src/title_frontier_patch.h).
// No title image, no mapping, no environment mutation, no game data.
#include "../src/title_frontier_patch.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace {
int checks = 0;
int failures = 0;

void check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAIL %s\n", what);
    }
}

std::vector<std::uint8_t> good_image() {
    std::vector<std::uint8_t> image(palmetto::title_frontier::kOutrecordCompareRva + 64, 0);
    std::memcpy(image.data() + palmetto::title_frontier::kOutrecordCompareRva,
                palmetto::title_frontier::kOutrecordBytes, palmetto::title_frontier::kOutrecordBytesCount);
    return image;
}

}  // namespace


// ---- synthetic memory for the subscriber-start guard/parse helper -------------------------------------------------
// The runtime image is 120 MB; the test uses a small synthetic image and a synthetic heap, and the shape's four
// large image-relative RVAs are replaced by small offsets. No title, no mapping, no GPU.
namespace {

struct FakeMemory {
    std::vector<std::uint8_t> storage;
    explicit FakeMemory(std::size_t size) : storage(size, 0) {}
    std::uintptr_t at(std::size_t offset) const { return reinterpret_cast<std::uintptr_t>(storage.data()) + offset; }
    bool put(std::size_t offset, const void* data, std::size_t bytes) {
        if (offset > storage.size() || bytes > storage.size() - offset) return false;
        std::memcpy(storage.data() + offset, data, bytes);
        return true;
    }
    bool put_u8(std::size_t offset, std::uint8_t value) { return put(offset, &value, sizeof value); }
    bool put_u16(std::size_t offset, std::uint16_t value) { return put(offset, &value, sizeof value); }
    bool put_u32(std::size_t offset, std::uint32_t value) { return put(offset, &value, sizeof value); }
    bool put_u64(std::size_t offset, std::uint64_t value) { return put(offset, &value, sizeof value); }
    static bool read(void* context, std::uintptr_t address, void* out, std::size_t bytes) noexcept {
        auto* self = static_cast<FakeMemory*>(context);
        if (!out || bytes == 0) return false;
        const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(self->storage.data());
        if (address < base) return false;
        const std::uintptr_t offset = address - base;
        if (offset > self->storage.size() || bytes > self->storage.size() - offset) return false;
        std::memcpy(out, self->storage.data() + offset, bytes);
        return true;
    }
    palmetto::title_frontier::MemoryReader reader() {
        return palmetto::title_frontier::MemoryReader{this, &FakeMemory::read};
    }
};

void image_u16(std::vector<std::uint8_t>& image, std::size_t offset, std::uint16_t value) {
    std::memcpy(image.data() + offset, &value, sizeof value);
}
void image_u32(std::vector<std::uint8_t>& image, std::size_t offset, std::uint32_t value) {
    std::memcpy(image.data() + offset, &value, sizeof value);
}
void image_u64(std::vector<std::uint8_t>& image, std::size_t offset, std::uint64_t value) {
    std::memcpy(image.data() + offset, &value, sizeof value);
}

struct SubscriberFixture {
    std::vector<std::uint8_t> image = std::vector<std::uint8_t>(0x400, 0);
    FakeMemory memory{0x1000};
    palmetto::title_frontier::SubscriberStartShape shape;

    SubscriberFixture() {
        shape.loading_word_rva = 0x20;
        shape.session_word_rva = 0x24;
        shape.manager_rva = 0x100;
        shape.container_offset = 0x40;  // container at image+0x140
        shape.loading_op_type_rva = 0x300;
        shape.entry_dispatch_rva = 0x310;
        shape.subscriber_start_rva = 0x320;
        const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(image.data());
        image_u32(image, 0x20, 2);  // loading word: load running
        image_u32(image, 0x24, 3);  // session word: app-state delivered
        image_u64(image, 0x100, base + 0x200);  // manager vtable, inside the image
        image_u64(image, 0x140 + 0x20, memory.at(0x100));  // container array (synthetic heap)
        image_u16(image, 0x140 + 0x28, 1);                 // one container record
        image_u64(image, 0x330, base + 0x300);  // loading-op vtable +0x30 type == image+0x300
        image_u64(image, 0x380 + 0x68, base + 0x320);  // subscriber vtable +0x68 == image+0x320 (start)

        memory.put_u64(0x108, memory.at(0x200));  // record 0 object
        memory.put_u64(0x200, base + 0x300);      // object vtable
        memory.put_u8(0x23a, 1);                  // object+0x3a: 0x51D9950 gate (non-zero = queued)
        memory.put_u64(0x228, memory.at(0x300));  // object+0x28: state object
        memory.put_u32(0x310, 1);                 // state+0x10: 1 = the walk's dispatch state
        memory.put_u64(0x340, memory.at(0x400));  // state+0x40: entry list
        memory.put_u16(0x348, 1);                 // starts
        memory.put_u16(0x34a, 0);                 // completions
        // entry 0 at 0x400, entry 1 at 0x468; dispatch at +0x50, subscriber at +0, flag at +0x24.
        memory.put_u64(0x400, memory.at(0x500));
        memory.put_u64(0x450, base + 0x310);
        memory.put_u8(0x424, 0x5a);
        memory.put_u64(0x468, memory.at(0x580));
        memory.put_u64(0x4b8, base + 0x310);
        memory.put_u8(0x48c, 0x00);
        memory.put_u64(0x500, base + 0x380);  // subscriber 0 vtable
        memory.put_u64(0x580, base + 0x380);  // subscriber 1 vtable
    }

    palmetto::title_frontier::SubscriberStartPlan plan() {
        return palmetto::title_frontier::plan_subscriber_starts(image.data(), image.size(), memory.reader(), shape);
    }
};

}  // namespace

int main() {
    using namespace palmetto::title_frontier;
    check(switch_enabled("1"), "exact 1 enables");
    check(!switch_enabled(nullptr), "unset disables");
    check(!switch_enabled(""), "empty disables");
    check(!switch_enabled("0"), "0 disables");
    check(!switch_enabled("01"), "01 disables");
    check(!switch_enabled("1 "), "padded 1 disables");
    check(!switch_enabled("true"), "true disables");

    check(kOutrecordBranchOriginal == 0x74 && kOutrecordBranchPatched == 0xEB, "branch bytes");
    check(kPresentKeyRvas[0] == 0x71B90ADu && kPresentKeyRvas[1] == 0x71B90ACu, "key RVAs");

    check(!check_outrecord_site(nullptr, 0).ok, "null image refused");
    auto small = std::vector<std::uint8_t>(64, 0);
    check(!check_outrecord_site(small.data(), small.size()).ok, "small image refused");

    auto image = good_image();
    check(check_outrecord_site(image.data(), image.size()).ok, "measured site accepted");
    for (std::size_t i = 0; i < kOutrecordBytesCount; ++i) {
        auto mutated = image;
        mutated[kOutrecordCompareRva + i] ^= 0xFFu;
        check(!check_outrecord_site(mutated.data(), mutated.size()).ok, "mutated site refused");
    }

    auto patch_image = image;
    std::uint8_t* branch = patch_image.data() + kOutrecordBranchRva;
    const SiteCheck patched = patch_outrecord_state2(patch_image.data(), patch_image.size(), branch);
    check(patched.ok, "patch accepted on measured site");
    check(*branch == kOutrecordBranchPatched, "branch byte patched");
    check(patch_image[kOutrecordCompareRva + 7] == kOutrecordBranchPatched, "je byte replaced");
    check(*branch != kOutrecordBranchOriginal, "original byte gone");

    auto refuse_image = image;
    refuse_image[kOutrecordCompareRva] = 0x90;
    std::uint8_t saved = refuse_image[kOutrecordBranchRva];
    const SiteCheck refused = patch_outrecord_state2(refuse_image.data(), refuse_image.size(),
                                                     refuse_image.data() + kOutrecordBranchRva);
    check(!refused.ok && std::strcmp(refused.reason, "dispatch site bytes differ") == 0, "bad site refused by name");
    check(refuse_image[kOutrecordBranchRva] == saved, "bad site not patched");

    check(kSession3CompletionRva == 0x78ACB20u, "session-3 completion RVA");
    check(kBootMediaGateRva == 0x71B9048u && kSessionStateRva == 0x98F828Cu, "gate/session RVAs");
    auto gate_image = std::vector<std::uint8_t>(kSessionStateRva + 8, 0);
    check(!present_keys_ready(gate_image.data(), gate_image.size()), "gate not ready at 0");
    gate_image[kBootMediaGateRva] = 2;
    check(!present_keys_ready(gate_image.data(), gate_image.size()), "gate 2 alone not enough (stage init 0)");
    *reinterpret_cast<std::uint32_t*>(gate_image.data() + kInitStateRva) = 2;
    check(!present_keys_ready(gate_image.data(), gate_image.size()), "stage 2 alone not enough (session 0)");
    *reinterpret_cast<std::uint32_t*>(gate_image.data() + kSessionStateRva) = 1;
    check(!present_keys_ready(gate_image.data(), gate_image.size()), "stage 2 + session 1 still not enough");
    *reinterpret_cast<std::uint32_t*>(gate_image.data() + kInitStateRva) = 3;
    check(present_keys_ready(gate_image.data(), gate_image.size()), "gate 2 + stage 3 + session 1 ready");
    gate_image[kBootMediaGateRva] = 1;
    check(!present_keys_ready(gate_image.data(), gate_image.size()), "gate not ready at 1");
    check(!present_keys_ready(nullptr, 0), "gate readiness refuses null");
    auto session_image = std::vector<std::uint8_t>(kSessionStateRva + 8, 0);
    check(!session3_ready(session_image.data(), session_image.size()), "stage2 gate not ready at init 0");
    *reinterpret_cast<std::uint32_t*>(session_image.data() + kInitStateRva) = 2;
    check(session3_ready(session_image.data(), session_image.size()), "stage2 gate ready at init 2");
    *reinterpret_cast<std::uint32_t*>(session_image.data() + kInitStateRva) = 1;
    check(!session3_ready(session_image.data(), session_image.size()), "stage2 gate not ready at init 1");

    // Boot-media producer switch: the event byte writer waits for the gate and sets bit 0 only.
    auto event_image = std::vector<std::uint8_t>(kBootMediaEventByteRva + 8, 0);
    check(!bootmedia_open_ready(event_image.data(), event_image.size()), "boot-media open not ready at gate 0");
    event_image[kBootMediaGateRva] = 2;
    check(!bootmedia_open_ready(event_image.data(), event_image.size()), "gate 2 alone not enough (init 0)");
    *reinterpret_cast<std::uint32_t*>(event_image.data() + kInitStateRva) = 3;
    check(bootmedia_open_ready(event_image.data(), event_image.size()), "boot-media open ready at gate 2 + stage 3");
    event_image[kBootMediaEventByteRva] = 0xFE;
    check(open_bootmedia_event(event_image.data(), event_image.size()), "event byte bit 0 was clear");
    check(event_image[kBootMediaEventByteRva] == 0xFF, "event byte bit 0 set, other bits kept");
    check(!open_bootmedia_event(event_image.data(), event_image.size()), "second set reports no change");
    check(!open_bootmedia_event(nullptr, 0), "event writer refuses null");
    // Frame-request producer: gated on stage 3 + session + the title's own AC, writes only AD.
    auto frame_image = std::vector<std::uint8_t>(kSessionStateRva + 8, 0);
    check(!frame_request_ready(frame_image.data(), frame_image.size()), "frame request not ready at 0");
    frame_image[kBootMediaGateRva] = 2;
    *reinterpret_cast<std::uint32_t*>(frame_image.data() + kInitStateRva) = 3;
    *reinterpret_cast<std::uint32_t*>(frame_image.data() + kSessionStateRva) = 13;
    check(!frame_request_ready(frame_image.data(), frame_image.size()), "AC closed: not ready");
    frame_image[kPresentKeyRvas[1]] = 1;
    check(frame_request_ready(frame_image.data(), frame_image.size()), "stage3 + session + AC ready");
    check(set_frame_request(frame_image.data(), frame_image.size()), "set AD");
    check(frame_image[kPresentKeyRvas[0]] == 1, "AD written to 1");
    check(!set_frame_request(nullptr, 0), "frame request refuses null");
    check(!write_session3_completion(nullptr, 0), "session-3 write refuses null");
    auto too_small = std::vector<std::uint8_t>(64, 0);
    check(!write_session3_completion(too_small.data(), too_small.size()), "session-3 write refuses short image");
    auto completion = std::vector<std::uint8_t>(kSession3CompletionRva + 8, 0);
    check(write_session3_completion(completion.data(), completion.size()), "session-3 write accepts sized image");
    check(completion[kSession3CompletionRva] == 1 && completion[kSession3CompletionRva + 1] == 0, "session-3 dword written alone");

    auto keys = std::vector<std::uint8_t>(kPresentKeyRvas[0] + 16, 0);
    force_present_keys(keys.data());
    check(kPresentKeyMaxWrites == 300 && kPresentKeyWriteIntervalMs == 2, "bounded burst constants");
    check(keys[kPresentKeyRvas[0]] == 1 && keys[kPresentKeyRvas[1]] == 1, "both keys forced to 1");
    // The two key RVAs are adjacent (0x71B90AD and 0x71B90AC); check outside the pair that the writer touched nothing.
    check(keys[kPresentKeyRvas[0] + 1] == 0, "byte after the key pair untouched");
    check(keys[kPresentKeyRvas[1] - 1] == 0, "byte before the key pair untouched");


    // ---- PALMETTO_TITLE_SUBSCRIBER_START guard/parse helper (synthetic memory only) -------------------------------
    {
        SubscriberFixture fixture;
        using namespace palmetto::title_frontier;
        check(!subscriber_start_ready(nullptr, 0, fixture.shape), "subscriber start refuses null image");
        auto subscriber_gate_image = fixture.image;
        image_u32(subscriber_gate_image, 0x20, 1);
        check(!subscriber_start_ready(subscriber_gate_image.data(), subscriber_gate_image.size(), fixture.shape),
              "subscriber start not ready at loading 1");
        image_u32(subscriber_gate_image, 0x20, 2);
        image_u32(subscriber_gate_image, 0x24, 2);
        check(!subscriber_start_ready(subscriber_gate_image.data(), subscriber_gate_image.size(), fixture.shape),
              "subscriber start not ready before the app-state delivery (session 2)");
        image_u32(subscriber_gate_image, 0x24, 3);
        check(subscriber_start_ready(subscriber_gate_image.data(), subscriber_gate_image.size(), fixture.shape),
              "subscriber start ready at loading 2 + session 3");
        check(!subscriber_start_ready(subscriber_gate_image.data(), 0x10, fixture.shape),
              "subscriber start refuses a short image");

        const SubscriberStartDiscovery found =
            discover_subscriber_start(fixture.image.data(), fixture.image.size(), fixture.shape);
        check(found.ok && found.manager == reinterpret_cast<std::uintptr_t>(fixture.image.data()) + 0x100,
              "discovery finds the manager address from the image RVA");
        check(found.container == reinterpret_cast<std::uintptr_t>(fixture.image.data()) + 0x140,
              "discovery finds the container at manager+offset");
        const SubscriberStartDiscovery short_found =
            discover_subscriber_start(fixture.image.data(), 0x100, fixture.shape);
        check(!short_found.ok &&
                  std::strcmp(short_found.reason, "image too small for the streaming manager") == 0,
              "discovery refuses an image that cannot hold the manager");

        const auto happy = fixture.plan();
        check(happy.ok, "plan accepts the measured shape");
        check(happy.operations == 1 && happy.starts == 1, "plan reports one operation and one start");
        check(happy.calls[0].entry == fixture.memory.at(0x400) &&
                  happy.calls[0].subscriber == fixture.memory.at(0x500) &&
                  happy.calls[0].dispatch == reinterpret_cast<std::uintptr_t>(fixture.image.data()) + 0x310 &&
                  happy.calls[0].start == reinterpret_cast<std::uintptr_t>(fixture.image.data()) + 0x320 &&
                  happy.calls[0].flag == 0x5a,
              "plan reads entry 0 subscriber/dispatch/start/flag");
        {
            SubscriberFixture two_entries;
            image_u16(two_entries.image, 0x168, 1);
            two_entries.memory.put_u16(0x348, 2);
            const auto plan = two_entries.plan();
            check(!plan.ok && std::strcmp(plan.reason,
                                           "subscriber entry this-address differs from the walk's aligned pointer") == 0,
                  "plan refuses a second entry whose walk this-address is not the entry base");
        }

        auto no_reader = fixture.image;
        {
            const MemoryReader empty{};
            const auto plan = plan_subscriber_starts(no_reader.data(), no_reader.size(), empty, fixture.shape);
            check(!plan.ok && std::strcmp(plan.reason, "no guarded reader") == 0, "plan refuses a null reader");
        }
        {
            auto plan_image = fixture.image;
            image_u32(plan_image, 0x20, 1);
            const auto plan = plan_subscriber_starts(plan_image.data(), plan_image.size(), fixture.memory.reader(),
                                                     fixture.shape);
            check(!plan.ok && std::strcmp(plan.reason, "loading/session gate not ready") == 0,
                  "plan refuses before the gate");
        }
        {
            auto plan_image = fixture.image;
            const auto plan = plan_subscriber_starts(plan_image.data(), 0x100, fixture.memory.reader(), fixture.shape);
            check(!plan.ok && std::strcmp(plan.reason, "image too small for the streaming manager") == 0,
                  "plan refuses an image too small for the manager");
        }
        {
            auto plan_image = fixture.image;
            image_u64(plan_image, 0x100, 0);
            const auto plan = plan_subscriber_starts(plan_image.data(), plan_image.size(), fixture.memory.reader(),
                                                     fixture.shape);
            check(!plan.ok && std::strcmp(plan.reason, "streaming manager not constructed") == 0,
                  "plan refuses a zero manager vtable");
        }
        {
            auto plan_image = fixture.image;
            image_u64(plan_image, 0x100, 0x1000);
            const auto plan = plan_subscriber_starts(plan_image.data(), plan_image.size(), fixture.memory.reader(),
                                                     fixture.shape);
            check(!plan.ok && std::strcmp(plan.reason, "manager vtable outside image") == 0,
                  "plan refuses a manager vtable outside the image");
        }
        {
            SubscriberFixture zero;
            image_u16(zero.image, 0x168, 0);
            const auto plan = zero.plan();
            check(plan.ok && plan.starts == 0 && plan.operations == 0, "plan accepts an empty container");
        }
        {
            SubscriberFixture many;
            image_u16(many.image, 0x168, 65);
            const auto plan = many.plan();
            check(!plan.ok && std::strcmp(plan.reason, "container count above 64") == 0,
                  "plan refuses a container count above 64");
        }
        {
            SubscriberFixture null_array;
            image_u64(null_array.image, 0x140 + 0x20, 0);
            const auto plan = null_array.plan();
            check(!plan.ok && std::strcmp(plan.reason, "container array null") == 0,
                  "plan refuses a null container array");
        }
        {
            SubscriberFixture bad_array;
            image_u64(bad_array.image, 0x140 + 0x20, 1);  // unmapped low address
            const auto plan = bad_array.plan();
            check(!plan.ok && std::strcmp(plan.reason, "container record unreadable") == 0,
                  "plan refuses an unreadable container record");
        }
        {
            SubscriberFixture bad_object_vtable;
            bad_object_vtable.memory.put_u64(0x200, 0x1000);
            const auto plan = bad_object_vtable.plan();
            check(!plan.ok && std::strcmp(plan.reason, "loading operation vtable outside image") == 0,
                  "plan refuses a loading-op vtable outside the image");
        }
        {
            SubscriberFixture other_type;
            other_type.memory.put_u64(0x200, reinterpret_cast<std::uintptr_t>(other_type.image.data()) + 0x380);
            // image+0x380+0x30 is zero, not image+0x300, so the object is a different type and is skipped.
            const auto plan = other_type.plan();
            check(plan.ok && plan.operations == 0 && plan.starts == 0, "plan skips another object type");
        }
        {
            SubscriberFixture not_queued;
            not_queued.memory.put_u8(0x23a, 0);
            const auto plan = not_queued.plan();
            check(plan.ok && plan.operations == 0 && plan.starts == 0, "plan skips an operation the 0x51D9950 gate leaves unqueued");
        }
        {
            SubscriberFixture not_ready;
            not_ready.memory.put_u32(0x310, 4);
            const auto plan = not_ready.plan();
            check(plan.ok && plan.operations == 0 && plan.starts == 0, "plan skips a non-1 operation state");
        }
        {
            SubscriberFixture bad_vtable;
            bad_vtable.memory.put_u64(0x500, 0x1000);
            const auto plan = bad_vtable.plan();
            check(!plan.ok && std::strcmp(plan.reason, "subscriber vtable outside image") == 0,
                  "plan refuses a subscriber vtable outside the image");
        }
        {
            SubscriberFixture bad_start;
            image_u64(bad_start.image, 0x380 + 0x68, reinterpret_cast<std::uintptr_t>(bad_start.image.data()) + 0x311);
            const auto plan = bad_start.plan();
            check(!plan.ok && std::strcmp(plan.reason, "subscriber start slot is not the measured start") == 0,
                  "plan refuses a subscriber start slot that is not the measured start");
        }
        {
            SubscriberFixture bad_dispatch;
            bad_dispatch.memory.put_u64(0x450, reinterpret_cast<std::uintptr_t>(bad_dispatch.image.data()) + 0x311);
            const auto plan = bad_dispatch.plan();
            check(!plan.ok && std::strcmp(plan.reason, "subscriber entry dispatch is not the measured thunk") == 0,
                  "plan refuses an entry dispatch that is not the measured thunk");
        }
        {
            SubscriberFixture null_subscriber;
            null_subscriber.memory.put_u64(0x400, 0);
            const auto plan = null_subscriber.plan();
            check(!plan.ok && std::strcmp(plan.reason, "subscriber entry has a null subscriber") == 0,
                  "plan refuses a null subscriber");
        }
        {
            SubscriberFixture too_many;
            too_many.memory.put_u16(0x348, 65);
            const auto plan = too_many.plan();
            check(!plan.ok && std::strcmp(plan.reason, "subscriber start count above 64") == 0,
                  "plan refuses a start count above 64");
        }
        {
            SubscriberFixture completions;
            completions.memory.put_u16(0x34a, 65);
            const auto plan = completions.plan();
            check(!plan.ok && std::strcmp(plan.reason, "subscriber completion count above 64") == 0,
                  "plan refuses a completion count above 64");
        }
        {
            SubscriberFixture null_list;
            null_list.memory.put_u64(0x340, 0);
            const auto plan = null_list.plan();
            check(!plan.ok && std::strcmp(plan.reason, "subscriber list null") == 0,
                  "plan refuses a null subscriber list");
        }
        {
            SubscriberFixture unreadable_flag;
            unreadable_flag.memory.put_u64(0x400, 0x100000000ull);
            const auto plan = unreadable_flag.plan();
            check(!plan.ok && std::strcmp(plan.reason, "subscriber vtable unreadable") == 0,
                  "plan refuses an unreadable subscriber pointer");
        }
    }

    std::printf("title_frontier_patch_test: %d checks, %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
