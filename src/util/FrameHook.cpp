#include "FrameHook.h"
#include <SKSE/SKSE.h>

namespace {
    void (*g_onFrame)() = nullptr;

    void OnMainThreadUpdate();
    REL::Relocation<decltype(OnMainThreadUpdate)> g_original;

    void OnMainThreadUpdate()
    {
        g_original();
        g_onFrame();
    }
}

void FrameHook::Install(void (*onFrame)())
{
    g_onFrame = onFrame;

    // The game's main update, the same call VR Editor hooks. Hooks on it chain.
    SKSE::AllocTrampoline(1 << 4);
    REL::Relocation<std::uintptr_t> mainUpdate{ REL::RelocationID(35565, 36564) };
    g_original = SKSE::GetTrampoline().write_call<5>(
        mainUpdate.address() + REL::Relocate(0x748, 0xc26, 0x7ee), &OnMainThreadUpdate);
}
