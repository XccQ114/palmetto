// PLM app-state notification shim (round-24 first-menus push).
//
// The title registers an app-state handler with RegisterAppStateChangeNotification (imported from
// api-ms-win-core-psm-appnotify-l1-1-0.dll, with RegisterAppConstrainedChangeNotification from -l1-1-1.dll) during the
// boot-media object construction 0x5A91C40. On the console the OS delivers an initial notification for the current
// state; on this desktop host the api set exists but never delivers a notification for the process, so the boot-media
// producer route (callback selector 0x2217C70 -> producer 0x2218180, which queues the state-2 item that sets
// 0x71B90AD and dispatches the type-0x24 item that sets 0x75DF0D8 -> AC 0x71B90AC) never runs. Measured boots read both
// present-pass keys 0 (docs/decomp_first_ui.md sections 11/17) and forcing the consumer keys deadlocked (section 20.8).
//
// PALMETTO_TITLE_APPSTATE_CALLBACK=1 answers the registration with one synthetic app-state change on the registering
// thread (the documented immediate initial notification), with the current-state value Running. It is a diagnostic that
// invents exactly the notification the host does not deliver; off, every call forwards to the host api set unchanged.
#include "shims.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace rt::shims::appnotify {
namespace {

struct AppStateChange {
    std::uint32_t reason;  // APPSTATE_CHANGE_REASON
    std::uint32_t state;   // APPLICATION_STATE (1 = running)
};

// Windows' PAPPSTATE_CHANGE_HANDLER passes the change FIRST and the registration context SECOND. The title's
// selector at 0x2217C70 tests RDX (the context) for non-null, tests CL (a byte of the change pointer) and then moves
// RDX into RCX before jumping to producer 0x2218180 - so the producer receives the boot-media object from the
// registration context, not the notification. Calling it as (context, change) passed the notification struct as the
// module object and crashed at 0x2217DF0 (wild read of +0x3B8).
using Handler = void (*)(const AppStateChange* change, void* context);

bool switch_on() {
    static const bool on = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_CALLBACK");
        return value && std::strcmp(value, "1") == 0;
    }();
    return on;
}

// PALMETTO_TITLE_APPSTATE_DELAY_MS: when the synthetic notification is delivered (default 60 s). Value switch: a
// negative or absent value keeps the default, and it is clamped to 10 minutes.
std::uint32_t delivery_delay_ms() {
    static const std::uint32_t value = [] {
        const char* text = std::getenv("PALMETTO_TITLE_APPSTATE_DELAY_MS");
        if (!text || !*text) return 60000u;
        const long parsed = std::strtol(text, nullptr, 10);
        if (parsed < 0) return 60000u;
        if (parsed > 600000) return 600000u;
        return static_cast<std::uint32_t>(parsed);
    }();
    return value;
}

// The host api set as the default path: forward the call exactly as before this shim existed.
template <class Fn>
Fn host_function(const char* dll, const char* name) {
    HMODULE module = ::GetModuleHandleA(dll);
    if (!module) module = ::LoadLibraryA(dll);
    return module ? reinterpret_cast<Fn>(::GetProcAddress(module, name)) : nullptr;
}

struct Registration {
    Handler callback = nullptr;
    void* context = nullptr;
};

Registration registrations[4];

// PALMETTO_TITLE_APPSTATE_PUMP: the delivery target of the task-queue pump hook in xgameruntime.cpp.
std::atomic<Handler> g_pump_callback{nullptr};
std::atomic<void*> g_pump_context{nullptr};
std::atomic<unsigned long long> g_pump_registered_at{0};
std::atomic<bool> g_pump_delivered{false};

// The app-constrained change callback (selector 0x2217C90): the sole entry to the phase routines 0x2217CC0/0x2217D50.
// Windows passes the change value and the registration context.
using ConstrainedHandler = void (*)(std::uint32_t change, void* context);
std::atomic<ConstrainedHandler> g_constrained_callback{nullptr};
std::atomic<void*> g_constrained_context{nullptr};
std::atomic<bool> g_constrained_delivered{false};

// The app-state selector's change argument is a small VALUE (BOOLEAN-like) in CL, context in RDX. A non-zero
// value takes the producer path 0x2218180 (arms class 0x10, sets the event bit and AD); a zero value takes the
// alternate path 0x22181F0, whose only effect is arming the frame-pass class 0x40 that the body's present pass waits on.
using ChangeCall = void (*)(std::uintptr_t change, void* context);

bool alternate_switch() {
    static const bool on = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_ALTERNATE");
        return value && (std::strcmp(value, "1") == 0 || std::strcmp(value, "2") == 0);
    }();
    return on;
}

// PALMETTO_TITLE_APPSTATE_ALTERNATE=2 delivers the alternate app-state change (value 0, arms the frame-pass class
// 0x40) BEFORE the producer change, because the producer call blocks on its enqueue and would otherwise never let the
// alternate run.
bool alternate_first() {
    static const bool on = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_ALTERNATE");
        return value && std::strcmp(value, "2") == 0;
    }();
    return on;
}

bool constrained_switch() {
    static const bool on = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_CONSTRAINED");
        return value && std::strcmp(value, "1") == 0;
    }();
    return on;
}

bool pump_switch() {
    static const bool on = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_PUMP");
        return value && std::strcmp(value, "1") == 0;
    }();
    return on;
}

unsigned configured_arm_bits() {
    static const unsigned value = [] {
        const char* text = std::getenv("PALMETTO_TITLE_APPSTATE_ARM_BITS");
        if (text && *text) {
            const unsigned long parsed = std::strtoul(text, nullptr, 16);
            if (parsed) return static_cast<unsigned>(parsed & 0xffu);
        }
        const char* flag = std::getenv("PALMETTO_TITLE_APPSTATE_ARM");
        return (flag && std::strcmp(flag, "1") == 0) ? 0x38u : 0u;
    }();
    return value;
}

bool trampoline_switch() {
    static const bool on = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_TRAMPOLINE");
        return value && std::strcmp(value, "1") == 0;
    }();
    return on;
}

bool configured_gate_restore() {
    static const bool on = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_GATE_RESTORE");
        return value && std::strcmp(value, "1") == 0;
    }();
    return on;
}

std::size_t store(Handler callback, void* context) {
    for (std::size_t i = 0; i < 4; ++i) {
        if (!registrations[i].callback) {
            registrations[i] = {callback, context};
            return i;
        }
    }
    return 0;
}

}  // namespace

HRESULT __stdcall register_app_state_change(Handler callback, void* context, void** registration) {
    if (!callback || !registration) return E_INVALIDARG;
    if (!switch_on()) {
        using Real = HRESULT(__stdcall*)(Handler, void*, void**);
        if (auto* real = host_function<Real>("api-ms-win-core-psm-appnotify-l1-1-0.dll",
                                           "RegisterAppStateChangeNotification")) {
            return real(callback, context, registration);
        }
        return E_NOTIMPL;
    }
    const std::size_t slot = store(callback, context);
    *registration = reinterpret_cast<void*>(static_cast<std::uintptr_t>(slot + 1));
    // PALMETTO_TITLE_APPSTATE_PUMP hands delivery to the title's own task-queue pump (xgameruntime.cpp wrapper);
    // otherwise the notification is delivered from a shim thread after the configured delay.
    if (pump_switch() || trampoline_switch()) {
        // Several components register app-state handlers through this shim. Only the title's registration carries a
        // non-null context (image+0x71B8C78, and a callback inside the title image); a loader/runtime component
        // registers with a null context and must not overwrite the delivery target (measured: the second registration
        // replaced the target and pump_tick returned at the null-context check, so no delivery happened at all).
        if (!context) {
            std::fprintf(stderr, "[rt] appnotify: registration with a null context ignored (callback %p)\n",
                         reinterpret_cast<void*>(callback));
            std::fflush(stderr);
            return S_OK;
        }
        if (g_pump_callback.load(std::memory_order_relaxed) != nullptr) {
            std::fprintf(stderr, "[rt] appnotify: additional app-state registration ignored (callback %p context %p)\n",
                         reinterpret_cast<void*>(callback), context);
            std::fflush(stderr);
            return S_OK;
        }
        g_pump_callback.store(callback);
        g_pump_context.store(context);
        g_pump_registered_at.store(GetTickCount64());
        g_pump_delivered.store(false);
        std::fprintf(stderr,
                     "[rt] appnotify: registration stored for the title-thread path (callback %p context %p tick %llu, "
                     "delay %u ms, pump %u trampoline %u)\n",
                     reinterpret_cast<void*>(callback), context,
                     static_cast<unsigned long long>(g_pump_registered_at.load()), delivery_delay_ms(),
                     pump_switch() ? 1u : 0u, trampoline_switch() ? 1u : 0u);
        std::fflush(stderr);
        return S_OK;
    }
    // Delivered asynchronously: calling the handler synchronously from inside the registration re-entered the module
    // during construction and the title never reached the renderer (a 240 s arm with 0 D3D12 calls). The real OS
    // delivers the initial notification after registration returns; 500 ms gives the module time to finish.
    static std::atomic<bool> delivered{false};
    if (!delivered.exchange(true)) {
        std::thread([callback, context] {
            // 60 s: the selector/producer are reached at 20 s, but the type-0x24 subscriber (handler 0x247B500) is not
            // registered yet (no poke hit), so nothing downstream changes. By 60 s the title is in session 3 and the
            // boot-media module has its subscriber list and frame loop running.
            std::this_thread::sleep_for(std::chrono::milliseconds(delivery_delay_ms()));
            // The title's selector tests CL (the low byte of the change pointer) and takes the alternate path when it
            // is zero. A heap/stack buffer can sit at a page-aligned address, so hand it an odd byte offset: the selector
            // then enters the producer 0x2218180 with the registration context.
            alignas(16) static thread_local unsigned char storage[64];
            auto* change = reinterpret_cast<AppStateChange*>(storage + 1);
            *change = AppStateChange{0, 1};  // reason unknown, state running
            std::fprintf(stderr,
                         "[rt] appnotify: synthetic app-state change delivered (reason %u state %u change %p context %p, "
                         "CL 0x%02x) to the boot-media handler\n",
                         change->reason, change->state, static_cast<void*>(change), context,
                         static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(change) & 0xffu));
            std::fflush(stderr);
            // Diagnostic: the producer 0x2218180 enters FUN_142217DE0 (the item enqueue helper) before it dispatches.
            // In the measured arm the dispatcher 0x2217B80 is never reached, so the helper may be waiting for ring
            // space. The ring fields (the helper's own offsets) are sampled once a second while the callback runs.
            std::thread monitor([context] {
                for (int i = 0; i < 60; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                    const auto* base = static_cast<const unsigned char*>(context);
                    std::uint32_t ring0 = 0, armed = 0, pending = 0;
                    std::uint64_t ring1 = 0;
                    std::memcpy(&ring0, base + 0x3b8, sizeof(ring0));
                    std::memcpy(&ring1, base + 0x3c0, sizeof(ring1));
                    std::memcpy(&armed, base + 0x3d0, 1);
                    std::memcpy(&pending, base + 0x3d4, sizeof(pending));
                    // PALMETTO_TITLE_APPSTATE_GATE_RESTORE=1: put the boot-media gate back to its normal 0x02 after the
                    // forced arm/dispatch, so the title's own frame loop keeps running instead of parking at 0x20. The
                    // event bit the handler set and the queued state-2 item then have a running loop to act on.
                    if (i == 0) {
                        const char* restore = std::getenv("PALMETTO_TITLE_APPSTATE_GATE_RESTORE");
                        if (restore && std::strcmp(restore, "1") == 0) {
                            auto* gate_byte = static_cast<unsigned char*>(context) + 0x3d0;
                            std::fprintf(stderr, "[rt] appnotify: gate restored 0x%02x -> 0x02\n",
                                         static_cast<unsigned>(*gate_byte));
                            *gate_byte = 0x02;
                            std::fflush(stderr);
                        }
                    }
                    const auto* image = static_cast<const unsigned char*>(context) - 0x71B8C78u;
                    const unsigned event_byte = image[0x75DF0D8u] & 0x01u;
                    const unsigned ad = image[0x71B90ADu];
                    const unsigned ac = image[0x71B90ACu];
                    std::fprintf(stderr,
                                 "[rt] appnotify monitor +%ds: ring0 0x%08x ring1 0x%016llx gate 0x%02x pending 0x%08x "
                                 "eventbit %u AD %u AC %u\n",
                                 i + 1, ring0, static_cast<unsigned long long>(ring1),
                                 static_cast<unsigned>(armed & 0xffu), pending, event_byte, ad, ac);
                    std::fflush(stderr);
                }
            });
            monitor.detach();
            // PALMETTO_TITLE_APPSTATE_ARM=1: the enqueue helper FUN_142217DE0 waits until the boot-media module's arm
            // mask (+0x3D0) has the item-class bits for the producer's calls (0x08, 0x10, 0x20). The monitor shows the
            // mask stuck at 0x02 in every measured arm, so the producer spins forever. Force those bits for the
            // diagnostic and see whether the dispatcher 0x2217B80 and handler 0x247B500 are then reached.
            // PALMETTO_TITLE_APPSTATE_ARM=1 ORs 0x38 into the boot-media gate/arm byte; PALMETTO_TITLE_APPSTATE_ARM_BITS=<hex>
            // forces an explicit mask instead (e.g. "1a" to arm the first two producer classes but not the post-dispatch
            // one). The byte is image+0x71B9048, i.e. context+0x3D0.
            static const unsigned arm_bits = [] {
                const char* text = std::getenv("PALMETTO_TITLE_APPSTATE_ARM_BITS");
                if (text && *text) {
                    const unsigned long parsed = std::strtoul(text, nullptr, 16);
                    if (parsed) return static_cast<unsigned>(parsed & 0xffu);
                }
                const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_ARM");
                return (value && std::strcmp(value, "1") == 0) ? 0x38u : 0u;
            }();
            // PALMETTO_TITLE_APPSTATE_OPENER=1: after the dispatch has set the event bit and AD, call the title's own
            // boot-media opener 0x2484A90 (tail jump 0x2218900 -> 0x2218910, the only AC setter) on a separate thread and
            // then keep re-opening AC once the present side clears it. This is the diagnostic for a media tick that is not
            // running in the 0x10/0x20 gate states.
            static const bool use_opener = [] {
                const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_OPENER");
                return value && std::strcmp(value, "1") == 0;
            }();
            // PALMETTO_TITLE_APPSTATE_TICK=1: instead of calling the opener directly, call the title's own media tick
            // 0x24846D0 every 16 ms from a helper thread. The tick is the function that reads the event bit and calls the
            // opener as part of its schedule (and may also consume/present the frame the body produces).
            static const bool use_tick = [] {
                const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_TICK");
                return value && std::strcmp(value, "1") == 0;
            }();
            if (use_tick) {
                std::thread([context] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
                    auto* image = static_cast<unsigned char*>(context) - 0x71B8C78u;
                    using Tick = void (*)();
                    auto* tick = reinterpret_cast<Tick>(image + 0x24846D0u);
                    for (int i = 0; i < 12000; ++i) {
                        tick();
                        if ((i % 200) == 0)
                            std::fprintf(stderr, "[rt] appnotify tick +%d: gate 0x%02x AC %u AD %u eventbit %u\n",
                                         i, static_cast<unsigned>(image[0x71B9048u]),
                                         static_cast<unsigned>(image[0x71B90ACu]),
                                         static_cast<unsigned>(image[0x71B90ADu]),
                                         static_cast<unsigned>(image[0x75DF0D8u] & 0x01u));
                        std::fflush(stderr);
                        std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    }
                }).detach();
            }
            if (use_opener) {
                std::thread([context] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
                    auto* image = static_cast<unsigned char*>(context) - 0x71B8C78u;
                    using Opener = void (*)();
                    auto* opener = reinterpret_cast<Opener>(image + 0x2484A90u);
                    for (int i = 0; i < 120; ++i) {
                        image[0x75DF0D8u] |= 0x01u;
                        opener();
                        if (i < 3 || (i % 20) == 0)
                            std::fprintf(stderr, "[rt] appnotify opener +%d: AC %u AD %u eventbit %u\n",
                                         i, static_cast<unsigned>(image[0x71B90ACu]),
                                         static_cast<unsigned>(image[0x71B90ADu]),
                                         static_cast<unsigned>(image[0x75DF0D8u] & 0x01u));
                        std::fflush(stderr);
                        std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    }
                }).detach();
            }
            if (arm_bits) {
                auto* gate_byte = static_cast<unsigned char*>(context) + 0x3d0;
                const unsigned before = *gate_byte;
                *gate_byte = static_cast<unsigned char>(before | arm_bits);
                std::fprintf(stderr, "[rt] appnotify: gate/arm byte forced 0x%02x -> 0x%02x (mask 0x%02x)\n", before,
                             static_cast<unsigned>(*gate_byte), arm_bits);
                std::fflush(stderr);
            }
            reinterpret_cast<ChangeCall>(callback)(1, context);
            if (alternate_switch()) reinterpret_cast<ChangeCall>(callback)(0, context);
            std::fprintf(stderr, "[rt] appnotify: callback returned\n");
            std::fflush(stderr);
        }).detach();
    }
    return S_OK;
}

// The pump hook's entry point: runs on the title's own task-queue-dispatch thread after the configured delay. Title
// code (producer 0x2218180 -> dispatcher -> handler -> media tick) is called here, on the title's thread; the shim
// worker path faults when it calls title code (media tick 0x24846F6 reads thread-local/pump state).
// PALMETTO_TITLE_LOADING_UPDATE=1: drive the title's own loading update (0x2257700, a void TLS function that walks
// the streaming subscriber list) on the title's media-tick thread at 10 Hz. The measured natural window stops driving it
// at 58 s, which is why the streaming subscriber start 0x2355DD0 never dispatches and the session-3 record never
// completes (docs/decomp_first_ui.md sections 20.22-20.23).
void loading_tick() {
    static const bool on = [] {
        const char* value = std::getenv("PALMETTO_TITLE_LOADING_UPDATE");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (!on || !switch_on()) return;
    void* context = g_pump_context.load(std::memory_order_relaxed);
    if (!context) return;
    static std::atomic<std::uint64_t> last_update_ms{0};
    static std::atomic<unsigned> updates{0};
    const std::uint64_t now_ms = GetTickCount64();
    if (now_ms - last_update_ms.load(std::memory_order_relaxed) < 100) return;
    last_update_ms.store(now_ms, std::memory_order_relaxed);
    auto* image = static_cast<unsigned char*>(context) - 0x71B8C78u;
    // The update's first branch checks a per-thread TLS byte (title TLS block +8); the title thread's block exists but
    // the byte is zero in our measured calls, so set it before the call and report the block once. The title TLS index
    // lives in the PE TLS directory's AddressOfIndex; the image is fixed-base (0x140000000).
    static std::atomic<bool> tls_logged{false};
    {
        const std::uint32_t pe = *reinterpret_cast<const std::uint32_t*>(image + 0x3c);
        const std::uint8_t* nt = image + pe;
        const std::uint16_t magic = *reinterpret_cast<const std::uint16_t*>(nt + 24);
        const std::uint8_t* opt = nt + 24;
        const std::uint32_t tls_dir_rva = *reinterpret_cast<const std::uint32_t*>(opt + (magic == 0x20b ? 112u : 96u) + 9u * 8u);
        const std::uint64_t image_base_va = *reinterpret_cast<const std::uint64_t*>(opt + 24);
        if (tls_dir_rva) {
            const auto* tls_dir = reinterpret_cast<const std::uint64_t*>(image + tls_dir_rva);
            const std::uint64_t index_va = tls_dir[2];  // AddressOfIndex (IMAGE_TLS_DIRECTORY64 field 2)
            static std::atomic<bool> tls_diag{false};
            const bool diag = !tls_diag.exchange(true);
            if (index_va >= image_base_va) {
                const auto* index_ptr = reinterpret_cast<const std::uint32_t*>(image + (index_va - image_base_va));
                const std::uint32_t index = *index_ptr;
                auto** tls_array = *reinterpret_cast<void***>(__readgsqword(0x58));
                if (diag)
                    std::fprintf(stderr,
                                 "[rt] appnotify pump: TLS resolve image %p base 0x%llx tls_rva 0x%x index_va 0x%llx "
                                 "index %u array %p block %p\n",
                                 static_cast<void*>(image), static_cast<unsigned long long>(image_base_va), tls_dir_rva,
                                 static_cast<unsigned long long>(index_va), index,
                                 static_cast<void*>(tls_array),
                                 static_cast<void*>(tls_array ? tls_array[index] : nullptr));
                if (diag) std::fflush(stderr);
                if (tls_array && !tls_array[index]) {
                    // The title's TLS block for this thread was never allocated (the pump/TLS init only ran on its own
                    // threads). Allocate it from the image's TLS template so the update's per-thread state has a home;
                    // the raw-data copy is the registered initialisation image, zero-filled to the declared size.
                    const std::uint64_t start_va = tls_dir[0];
                    const std::uint64_t end_va = tls_dir[1];
                    const std::uint32_t zero_fill = *reinterpret_cast<const std::uint32_t*>(
                        reinterpret_cast<const std::uint8_t*>(tls_dir) + 32);
                    const std::uint64_t raw_size = end_va > start_va ? end_va - start_va : 0;
                    const std::uint64_t block_size = raw_size + zero_fill;
                    if (block_size && block_size <= (1u << 20)) {
                        auto* fresh = static_cast<std::uint8_t*>(
                            VirtualAlloc(nullptr, block_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
                        if (fresh) {
                            if (raw_size && start_va >= image_base_va)
                                std::memcpy(fresh, image + (start_va - image_base_va), raw_size);
                            tls_array[index] = fresh;
                            std::fprintf(stderr,
                                         "[rt] appnotify pump: TLS block allocated for thread at %p (index %u, %llu "
                                         "raw + %u zero)\n",
                                         static_cast<void*>(fresh), index,
                                         static_cast<unsigned long long>(raw_size), zero_fill);
                            std::fflush(stderr);
                        }
                    }
                }
                // The loader rewrites the image's index-0 TLS reads to its own /GA view in TEB->TlsSlots: view[0]
                // and view[module index] are this thread's real block. Prefer that block over the raw template one.
                std::uint8_t* loader_block = nullptr;
                {
                    auto** tls_slots = reinterpret_cast<void**>(__readgsqword(0x30) + 0x1480u);
                    for (int slot = 0; slot < 8; ++slot) {
                        auto** view = reinterpret_cast<void**>(tls_slots[slot]);
                        if (!view || !view[0] || index >= 64) continue;
                        auto* candidate = static_cast<std::uint8_t*>(view[index]);
                        if (candidate && candidate == static_cast<std::uint8_t*>(view[0])) {
                            loader_block = candidate;
                            static std::atomic<bool> logged_view{false};
                            if (!logged_view.exchange(true))
                                std::fprintf(stderr,
                                             "[rt] appnotify pump: loader TLS view slot %d at %p, image block %p (index "
                                             "%u)\n",
                                             slot, static_cast<void*>(view), static_cast<void*>(candidate), index);
                            break;
                        }
                    }
                }
                if (loader_block) {
                    const unsigned before = loader_block[8];
                    // Keep the byte 0: the update body calls its per-thread initialiser when it sees 0, and the measured
                    // block is already 1 (so the initialiser was skipped by the title too). A run with 0 lets the
                    // initialiser run on this thread, which is what the crash at game+0xB87495 (stale per-thread
                    // pointer) suggests is missing.
                    loader_block[8] = 0;
                    std::fprintf(stderr, "[rt] appnotify pump: loader TLS block %p byte8 %u -> 0 (initialiser path)\n",
                                 static_cast<void*>(loader_block), before);
                    std::fflush(stderr);
                }
                if (tls_array && tls_array[index] && !loader_block) {
                    // The title's TLS callbacks are the thread-attach half of its runtime init; a bare template block is
                    // not enough (the measured crash at game+0x43ADFB0 comes from running title code on a thread whose
                    // callbacks never ran). Call them once for this thread before the update body.
                    static std::atomic<bool> tls_callbacks_called{false};
                    if (!tls_callbacks_called.exchange(true)) {
                        const std::uint64_t callbacks_va = tls_dir[3];
                        if (callbacks_va >= image_base_va) {
                            const auto* callbacks =
                                reinterpret_cast<const std::uint64_t*>(image + (callbacks_va - image_base_va));
                            for (int i = 0; i < 16 && callbacks[i]; ++i) {
                                using TlsCallback = void (*)(void*, std::uint32_t, void*);
                                auto* callback = reinterpret_cast<TlsCallback>(static_cast<std::uintptr_t>(callbacks[i]));
                                std::fprintf(stderr,
                                             "[rt] appnotify pump: title TLS callback %d at %p for thread (attach)\n", i,
                                             reinterpret_cast<void*>(callback));
                                std::fflush(stderr);
                                callback(reinterpret_cast<void*>(image), 2 /* DLL_THREAD_ATTACH */, nullptr);
                            }
                        }
                    }
                    auto* block = static_cast<unsigned char*>(tls_array[index]);
                    const unsigned before = block[8];
                    block[8] = 1;
                    if (!tls_logged.exchange(true))
                        std::fprintf(stderr,
                                     "[rt] appnotify pump: loading update TLS block %p index %u byte8 %u -> 1\n",
                                     static_cast<void*>(block), index, before);
                }
            }
        }
    }
    // The natural caller (wrapper image+0x4FD1AD0) sets the global "inside loading update" flag
    // (image+0x98C13C4, RVAs of the wrapper's flag store at 0x4FD1AF0) to 1 around the update and back to 0 after it.
    // Reproduce that scope: title code inside the update checks it.
    const std::uint8_t flag_before = image[0x98C13C4u];
    image[0x98C13C4u] = 1;
    using LoadingUpdate = void (*)();
    reinterpret_cast<LoadingUpdate>(image + 0x2257700u)();
    // The wrapper's second half: the loading manager's own per-frame update (state-gated, calls the manager's
    // subscriber/stream machinery). Run it inside the same scope, after the update.
    using LoadingManagerUpdate = void (*)();
    reinterpret_cast<LoadingManagerUpdate>(image + 0x4FD1B20u)();
    image[0x98C13C4u] = flag_before;
    const unsigned count = updates.fetch_add(1, std::memory_order_relaxed) + 1;
    if (count <= 3 || count % 50 == 0) {
        // The update's own gate: DAT_147453ed4/ed5 (RVAs 0x7453ED4/0x7453ED5) decide whether 0x2257700 does any work;
        // the loading tick at 0x7453ED0 is the value the loading state machine advances. These are the fields the next
        // step has to satisfy, so print them with each bounded sample.
        const unsigned gate = image[0x7453ED4u];
        const unsigned walk_gate = image[0x7453ED5u];
        std::uint32_t loading_tick = 0;
        std::memcpy(&loading_tick, image + 0x7453ED0u, sizeof(loading_tick));
        std::fprintf(stderr, "[rt] appnotify pump: loading update %u (title thread) gate 0x%02x walk 0x%02x tick %u\n",
                     count, gate, walk_gate, loading_tick);
    }
    std::fflush(stderr);
}

// PALMETTO_TITLE_RECORD_COMPLETE=1: falsifier for the session-3 content gate. The loader completion dword
// image+0x78ACB20 is only written by 0x5862370(record, &index) after the streaming subscriber gate passes; with the
// streamed job missing it never runs. Call the writer directly on the media-tick thread once, after the app-state
// delivery and with the session word past 3, so the record (and the callbacks the loader polls) see a completion tick.
void record_completion_tick() {
    static const bool on = [] {
        const char* value = std::getenv("PALMETTO_TITLE_RECORD_COMPLETE");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (!on) return;
    static std::atomic<bool> done{false};
    if (done.load(std::memory_order_relaxed)) return;
    void* context = g_pump_context.load(std::memory_order_relaxed);
    if (!context) return;
    auto* image = static_cast<unsigned char*>(context) - 0x71B8C78u;
    std::uint32_t session = 0;
    std::memcpy(&session, image + 0x98F828Cu, sizeof(session));
    if (session < 3) return;
    if (done.exchange(true)) return;
    auto* record = image + 0x78AC9C8u;
    int index = 4;
    using Writer = void (*)(void*, int*);
    std::fprintf(stderr,
                 "[rt] appnotify pump: record completion: calling writer 0x5862370(record %p, index %d) with session %u\n",
                 static_cast<void*>(record), index, session);
    std::fflush(stderr);
    reinterpret_cast<Writer>(image + 0x5862370u)(record, &index);
    std::fprintf(stderr, "[rt] appnotify pump: record completion writer returned\n");
    std::fflush(stderr);
}

void pump_tick() {
    loading_tick();
    record_completion_tick();
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true))
        std::fprintf(stderr, "[rt] appnotify pump: pump_tick entered (switch %u pump %u)\n",
                     switch_on() ? 1u : 0u, pump_switch() ? 1u : 0u);
    if (!switch_on() || !(pump_switch() || trampoline_switch())) return;
    if (g_pump_delivered.load(std::memory_order_relaxed)) return;
    Handler callback = g_pump_callback.load(std::memory_order_relaxed);
    void* context = g_pump_context.load(std::memory_order_relaxed);
    if (!callback || !context) {
        static std::atomic<bool> once{false};
        if (!once.exchange(true))
            std::fprintf(stderr, "[rt] appnotify pump: no registered callback yet (callback %p context %p)\n",
                         reinterpret_cast<void*>(callback), context);
        return;
    }
    const unsigned long long registered = g_pump_registered_at.load(std::memory_order_relaxed);
    if (!registered || GetTickCount64() < registered + delivery_delay_ms()) return;
    if (g_pump_delivered.exchange(true)) return;
    auto* gate = static_cast<unsigned char*>(context) + 0x3d0;
    const unsigned mask = configured_arm_bits();
    if (mask) {
        const unsigned before = *gate;
        *gate = static_cast<unsigned char>(before | mask);
        std::fprintf(stderr, "[rt] appnotify pump: gate/arm byte forced 0x%02x -> 0x%02x (mask 0x%02x)\n", before,
                     static_cast<unsigned>(*gate), mask);
    }
    // Console order: constrained change TRUE first (phase 0x02 -> 0x04 -> poll -> 0x08), then the app-state change.
    // The app-state change is delivered twice: value 1 takes the producer path (event bit, AD, arm class 0x10) and
    // value 0 takes the alternate path 0x22181F0, which arms the frame-pass class 0x40 the body's present pass waits
    // on (that bit has no other armer in the image).
    ChangeCall const call = reinterpret_cast<ChangeCall>(callback);
    static const bool deliver_constrained = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_CONSTRAINED");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (deliver_constrained && !g_constrained_delivered.exchange(true)) {
        ConstrainedHandler constrained = g_constrained_callback.load();
        void* constrained_context = g_constrained_context.load();
        if (constrained && constrained_context) {
            std::fprintf(stderr, "[rt] appnotify pump: constrained change 1 -> selector %p context %p\n",
                         reinterpret_cast<void*>(constrained), constrained_context);
            std::fflush(stderr);
            constrained(1, constrained_context);
        }
    }
    // PALMETTO_TITLE_APPSTATE_ARM_FRAME_PASS=1: the media/UI present body enters FUN_142217DE0 with item class 0x40
    // and parks on the gate semaphore context+0x3D8 until gate image+0x71B9048 has bit 0x40 (the only armer is the
    // selector's CL==0 path, which crashed when called directly). Arm the bit and release the parked waiters before the
    // app-state call so the producer can proceed and the body pass can complete.
    static const bool arm_frame_pass = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_ARM_FRAME_PASS");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (arm_frame_pass) {
        // A single arm is overwritten by the producer's phase setter (it stores 0x10, clearing 0x40) before the body
        // pass runs. A separate shim thread therefore keeps bit 0x40 set and releases the gate waiters for two minutes;
        // the title's own title-code calls stay untouched.
        std::thread([context] {
            auto* ctx = static_cast<unsigned char*>(context);
            unsigned arms = 0, releases = 0;
            for (int i = 0; i < 60000; ++i) {
                const unsigned before = ctx[0x3d0];
                // 0x6A | 0x80: the permit bits the producer's enqueue classes and the body's present pass wait on
                // (0x02/0x08/0x20/0x40), plus 0x80 as the next predicted class. The title's setter overwrites the
                // byte, so the hold re-adds them every 2 ms while releasing the parked waiters.
                constexpr unsigned kFramePassMask = 0xEAu;
                if ((before & kFramePassMask) != kFramePassMask) {
                    ctx[0x3d0] = static_cast<unsigned char>(before | kFramePassMask);
                    ++arms;
                }
                std::int32_t pending = 0;
                std::memcpy(&pending, ctx + 0x3d4, sizeof pending);
                HANDLE gate_semaphore = nullptr;
                std::memcpy(&gate_semaphore, ctx + 0x3d8, sizeof gate_semaphore);
                if (gate_semaphore != nullptr && pending > 0) {
                    ReleaseSemaphore(gate_semaphore, pending, nullptr);
                    releases += static_cast<unsigned>(pending);
                }
                if (i == 0 || (i % 5000) == 0)
                    std::fprintf(stderr,
                                 "[rt] appnotify pump: frame-pass hold gate 0x%02x -> 0x%02x (arms %u releases %u)\n", before,
                                 static_cast<unsigned>(ctx[0x3d0]), arms, releases);
                std::fflush(stderr);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            std::fprintf(stderr, "[rt] appnotify pump: frame-pass hold ended (arms %u releases %u)\n", arms, releases);
            std::fflush(stderr);
        }).detach();
    }
    if (alternate_switch() && alternate_first()) {
        std::fprintf(stderr, "[rt] appnotify pump: alternate app-state change 0 first (frame-pass class 0x40)\n");
        std::fflush(stderr);
        call(0, context);
        std::fprintf(stderr, "[rt] appnotify pump: alternate change returned\n");
        std::fflush(stderr);
    }
    std::fprintf(stderr, "[rt] appnotify pump: app-state change 1 on the title pump thread (context %p)\n", context);
    std::fflush(stderr);
    call(1, context);
    std::fprintf(stderr, "[rt] appnotify pump: app-state change 1 returned\n");
    std::fflush(stderr);
    if (alternate_switch() && !alternate_first()) {
        std::fprintf(stderr, "[rt] appnotify pump: alternate app-state change 0 (frame-pass class 0x40)\n");
        std::fflush(stderr);
        call(0, context);
        std::fprintf(stderr, "[rt] appnotify pump: alternate change returned\n");
        std::fflush(stderr);
    }
    if (configured_gate_restore()) {
        const unsigned before = *gate;
        *gate = 0x02;
        std::fprintf(stderr, "[rt] appnotify pump: gate restored 0x%02x -> 0x02\n", before);
        std::fflush(stderr);
    }
    // PALMETTO_TITLE_APPSTATE_GATE_HOLD=1: keep the gate at its normal 0x02 for two minutes after the dispatch. The
    // title's own frame handler moves it to 0x10/0x20, where the media tick stops calling the AC opener; holding 0x02
    // keeps the normal pre-stage path alive so the tick can open AC each frame.
    static const bool hold_gate = [] {
        const char* value = std::getenv("PALMETTO_TITLE_APPSTATE_GATE_HOLD");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (hold_gate) {
        std::thread([context] {
            auto* held_gate = static_cast<unsigned char*>(context) + 0x3d0;
            for (int i = 0; i < 60000; ++i) {
                if (*held_gate != 0x02) *held_gate = 0x02;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            std::fprintf(stderr, "[rt] appnotify pump: gate hold ended\n");
            std::fflush(stderr);
        }).detach();
    }
}

HRESULT __stdcall unregister_app_state_change(void* registration) {
    if (!switch_on()) {
        using Real = HRESULT(__stdcall*)(void*);
        if (auto* real = host_function<Real>("api-ms-win-core-psm-appnotify-l1-1-0.dll",
                                           "UnregisterAppStateChangeNotification")) {
            return real(registration);
        }
        return E_NOTIMPL;
    }
    const auto slot = reinterpret_cast<std::uintptr_t>(registration);
    if (slot >= 1 && slot <= 4) registrations[slot - 1] = {};
    return S_OK;
}

HRESULT __stdcall register_app_constrained_change(void* selector, void* context, void** registration) {
    if (!selector || !registration) return E_INVALIDARG;
    if (!switch_on()) {
        using Real = HRESULT(__stdcall*)(void*, void*, void**);
        if (auto* real = host_function<Real>("api-ms-win-core-psm-appnotify-l1-1-1.dll",
                                           "RegisterAppConstrainedChangeNotification")) {
            return real(selector, context, registration);
        }
        return E_NOTIMPL;
    }
    // The selector 0x2217C90 is the sole entry to the phase routines 0x2217CC0/0x2217D50 (phases 4/1, ring states
    // 4/5/8/9, notifications 0x26/0x27). Store it; pump_tick delivers the constrained change under
    // PALMETTO_TITLE_APPSTATE_CONSTRAINED=1.
    g_constrained_callback.store(reinterpret_cast<ConstrainedHandler>(selector));
    g_constrained_context.store(context);
    g_constrained_delivered.store(false);
    *registration = reinterpret_cast<void*>(static_cast<std::uintptr_t>(2));
    return S_OK;
}

HRESULT __stdcall unregister_app_constrained_change(void* registration) {
    if (!switch_on()) {
        using Real = HRESULT(__stdcall*)(void*);
        if (auto* real = host_function<Real>("api-ms-win-core-psm-appnotify-l1-1-1.dll",
                                           "UnregisterAppConstrainedChangeNotification")) {
            return real(registration);
        }
        return E_NOTIMPL;
    }
    return S_OK;
}

}  // namespace rt::shims::appnotify

SHIM_TABLE(appnotify,
    {"api-ms-win-core-psm-appnotify-l1-1-0.dll", "RegisterAppStateChangeNotification",
     reinterpret_cast<void*>(&rt::shims::appnotify::register_app_state_change)},
    {"api-ms-win-core-psm-appnotify-l1-1-0.dll", "UnregisterAppStateChangeNotification",
     reinterpret_cast<void*>(&rt::shims::appnotify::unregister_app_state_change)},
    {"api-ms-win-core-psm-appnotify-l1-1-1.dll", "RegisterAppConstrainedChangeNotification",
     reinterpret_cast<void*>(&rt::shims::appnotify::register_app_constrained_change)},
    {"api-ms-win-core-psm-appnotify-l1-1-1.dll", "UnregisterAppConstrainedChangeNotification",
     reinterpret_cast<void*>(&rt::shims::appnotify::unregister_app_constrained_change)},
);