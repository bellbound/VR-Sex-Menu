#pragma once

#include <RE/Skyrim.h>

/// A beam from a hand, drawn with the game's own teleport arc. From VR Editor.
namespace AimBeam
{
    /// Call every frame while it should be there. `valid` picks the colour.
    void Show(const RE::NiPoint3& start, const RE::NiPoint3& end, bool valid);
    void Hide();
}
