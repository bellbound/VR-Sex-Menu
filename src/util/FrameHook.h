#pragma once

/// Calls one function every frame on the game's main thread.
namespace FrameHook
{
    /// Call once, while the plugin loads.
    void Install(void (*onFrame)());
}
