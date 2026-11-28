// Declarations for the PLM app-state notification shim (see appnotify.cpp).
#pragma once

namespace rt::shims::appnotify {

// Called from a title-owned pump (the XTaskQueueDispatch wrapper in xgameruntime.cpp) so the synthesized
// app-state notification runs on the title's own thread instead of a shim worker thread.
void pump_tick();
void loading_tick();

}  // namespace rt::shims::appnotify
