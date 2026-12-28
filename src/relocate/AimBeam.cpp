#include "AimBeam.h"

namespace {
    // The arc's own size, stretched to a thin straight line
    constexpr float kWidth = 0.25f;
    constexpr float kLengthPerUnit = 0.022f;

    RE::NiNode* GetArc()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* nodes = player ? player->GetVRNodeData() : nullptr;
        return nodes ? nodes->SpellOrigin.get() : nullptr;
    }

    void SetShown(RE::NiAVObject* node, bool shown)
    {
        if (shown) {
            node->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
        } else {
            node->GetFlags().set(RE::NiAVObject::Flag::kHidden);
        }
    }
}

void AimBeam::Show(const RE::NiPoint3& start, const RE::NiPoint3& end, bool valid)
{
    auto* arc = GetArc();
    if (!arc || arc->GetChildren().size() < 2) return;
    auto* validArc = arc->GetChildren()[0].get();
    auto* invalidArc = arc->GetChildren()[1].get();
    const float length = start.GetDistance(end);
    if (!validArc || !invalidArc || length <= 0.0f) return;

    // The arc sits at the far end and runs back along its Y axis
    const RE::NiPoint3 back = (start - end) / length;
    RE::NiPoint3 right = RE::NiPoint3(0.0f, 0.0f, 1.0f).Cross(back);
    if (right.Unitize() < 0.001f) right = { 1.0f, 0.0f, 0.0f };
    const RE::NiPoint3 up = back.Cross(right);

    RE::NiMatrix3 rotation;
    for (int row = 0; row < 3; ++row) {
        rotation.entry[row][0] = right[row] * kWidth;
        rotation.entry[row][1] = back[row] * length * kLengthPerUnit;
        rotation.entry[row][2] = up[row] * kWidth;
    }
    arc->local.translate = end;
    arc->local.rotate = rotation;

    SetShown(arc, true);
    SetShown(validArc, valid);
    SetShown(invalidArc, !valid);

    RE::NiUpdateData update;
    arc->Update(update);
}

void AimBeam::Hide()
{
    if (auto* arc = GetArc()) SetShown(arc, false);
}
