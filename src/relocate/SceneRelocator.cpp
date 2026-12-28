#include "SceneRelocator.h"
#include "AimBeam.h"
#include "../MenuChecker.h"
#include "../VRSexMenuManager.h"
#include "../api/ThreeDUIInterface001.h"
#include "../ostim/OStimPluginInterface/ModAPI/OstimNG-API-Thread.h"
#include "../ostim/OstimStandaloneSceneLoader.h"
#include "../ostim/OstimVRApi.h"
#include "../ostim/ThreadTracker.h"
#include <SKSE/SKSE.h>
#include <spdlog/spdlog.h>
#include <numbers>

namespace {
    constexpr float kMaxDistance = 1500.0f;   // about 20 m
    constexpr float kMinFloorNormalZ = 0.6f;  // steeper than about 50 degrees is a wall
    constexpr float kWallClearance = 40.0f;   // from a wall that was pointed at
    constexpr float kMaxDropToFloor = 500.0f;
    constexpr RE::FormID kXMarker = 0x3B;

    OstimNG_API::Thread::IThreadInterface* g_ostim = nullptr;

    struct Hit
    {
        RE::NiPoint3 point;
        RE::NiPoint3 normal;
    };

    /// The first surface along a ray, looking through people
    std::optional<Hit> CastRay(RE::NiPoint3 from, const RE::NiPoint3& direction, float distance)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->GetParentCell() : nullptr;
        auto* world = cell ? cell->GetbhkWorld() : nullptr;
        auto* filter = RE::bhkCollisionFilter::GetSingleton();
        if (!world || !filter) return std::nullopt;

        const float scale = RE::bhkWorld::GetWorldScale();
        for (int people = 0; people < 16 && distance > 0.0f; ++people) {
            RE::bhkPickData pick;
            pick.rayInput.from = from * scale;
            pick.rayInput.to = (from + direction * distance) * scale;
            // As line of sight, which passes the boxes around trees
            pick.rayInput.filterInfo.SetSystemGroup(filter->GetNewSystemGroup());
            pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
            world->PickObject(pick);
            if (!pick.rayOutput.HasHit()) return std::nullopt;

            const float travelled = distance * pick.rayOutput.hitFraction;
            const RE::NiPoint3 point = from + direction * travelled;
            auto* collidable = pick.rayOutput.rootCollidable;
            auto* ref = collidable ? RE::TESHavokUtilities::FindCollidableRef(*collidable) : nullptr;
            if (!ref || !ref->As<RE::Actor>()) {
                const auto& normal = pick.rayOutput.normal.quad.m128_f32;
                return Hit{ point, { normal[0], normal[1], normal[2] } };
            }
            from = point + direction;
            distance -= travelled + 1.0f;
        }
        return std::nullopt;
    }

    /// Where a scene would stand: the surface itself, or the floor below a wall
    std::optional<RE::NiPoint3> FindSpot(const std::optional<Hit>& hit)
    {
        if (!hit) return std::nullopt;
        if (hit->normal.z >= kMinFloorNormalZ) return hit->point;

        const auto floor = CastRay(hit->point + hit->normal * kWallClearance,
            { 0.0f, 0.0f, -1.0f }, kMaxDropToFloor);
        if (!floor || floor->normal.z < kMinFloorNormalZ) return std::nullopt;
        return floor->point;
    }

    /// The direction a scene faces, worked back from one of its actors. The player
    /// is the last choice: on VR the body in the scene is turned apart from them.
    float GetSceneHeading(int32_t threadId, const std::vector<RE::Actor*>& actors)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto* scene = Ostim::OstimStandaloneSceneLoader::GetSingleton()->GetScene(
            ThreadTracker::GetSingleton()->GetCurrentSceneId(threadId));

        for (auto* actor : actors) {
            if (!actor || actor == player) continue;
            const int32_t index = g_ostim->GetActorPosition(threadId, actor->GetFormID());
            if (index < 0) continue;

            float degrees = 0.0f;
            OstimNG_API::Thread::ActorAlignmentData alignment{};
            if (g_ostim->GetActorAlignment(threadId, index, &alignment)) {
                degrees += alignment.rotation;
            }
            if (scene) {
                degrees += scene->offset.rotation;
                if (static_cast<size_t>(index) < scene->actors.size()) {
                    degrees += scene->actors[index].offset.rotation;
                }
            }
            return actor->GetAngleZ() - degrees * std::numbers::pi_v<float> / 180.0f;
        }
        return player->GetAngleZ();
    }

    void DeleteMarker(RE::ObjectRefHandle handle)
    {
        if (auto marker = handle.get()) {
            marker->Disable();
            marker->SetDelete(true);
        }
    }

    class FurnitureChangedSink : public RE::BSTEventSink<SKSE::ModCallbackEvent>
    {
        RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* event,
            RE::BSTEventSource<SKSE::ModCallbackEvent>*) override
        {
            if (event && event->eventName == "ostim_furniturechanged") {
                const auto threadId = static_cast<int32_t>(event->numArg);
                SKSE::GetTaskInterface()->AddTask([threadId] {
                    SceneRelocator::GetSingleton()->OnFurnitureChanged(threadId);
                });
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };
}

void SceneRelocator::Initialize()
{
    g_ostim = OstimNG_API::Thread::GetAPI("VRSexMenu", REL::Version(1, 0, 0, 0));
    if (!g_ostim || !InputManager::GetSingleton()->IsInitialized()) {
        spdlog::warn("SceneRelocator: no OStim thread API or no controller input, scenes cannot be moved");
        return;
    }

    static FurnitureChangedSink sink;
    SKSE::GetModCallbackEventSource()->AddEventSink(&sink);

    ThreadTracker::GetSingleton()->AddThreadEndedListener(
        [this](int32_t threadId) { OnThreadEnded(threadId); });

    InputManager::GetSingleton()->AddVrButtonCallback(
        vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Trigger) |
            vr::ButtonMaskFromId(vr::k_EButton_Grip) |
            vr::ButtonMaskFromId(vr::k_EButton_ApplicationMenu),
        [this](bool isLeft, bool isReleased, vr::EVRButtonId buttonId) {
            return OnButton(isLeft, isReleased, buttonId);
        });

    m_available = true;
}

bool SceneRelocator::OnButton(bool isLeft, bool isReleased, vr::EVRButtonId buttonId)
{
    if (!m_aiming || isReleased || MenuChecker::IsGameStopped()) return false;

    if (buttonId != vr::k_EButton_SteamVR_Trigger) {
        m_request = Request::Cancel;
    } else if (isLeft == m_isLeftHand) {
        m_request = Request::Confirm;
    }
    return true;  // none of them reach the game while aiming
}

void SceneRelocator::StartAiming(int32_t threadId, bool isLeftHand, std::function<void()> onDone)
{
    if (!m_available) return;
    CancelAiming();

    m_threadId = threadId;
    m_isLeftHand = isLeftHand;
    m_onDone = std::move(onDone);
    m_request = Request::None;
    m_aiming = true;
    spdlog::info("SceneRelocator: Aiming for thread {}", threadId);
}

void SceneRelocator::CancelAiming()
{
    if (m_aiming) StopAiming();
}

void SceneRelocator::StopAiming()
{
    m_aiming = false;
    HideVisuals();
    if (auto onDone = std::exchange(m_onDone, nullptr)) onDone();
}

void SceneRelocator::Reset()
{
    CancelAiming();
    m_markers.clear();  // temporary references, gone with the old game
}

void SceneRelocator::HideVisuals()
{
    AimBeam::Hide();
    ShowRing(std::nullopt);
}

void SceneRelocator::ShowRing(const std::optional<RE::NiPoint3>& spot)
{
    if (!m_ringRoot) {
        auto* api = VRSexMenuManager::GetSingleton()->GetInterface();
        if (!spot || !api) return;

        auto rootConfig = P3DUI::RootConfig::Default("vrsexmenu_relocate_ring", "VRSexMenu");
        rootConfig.interactive = false;
        m_ringRoot = api->GetOrCreateRoot(rootConfig);
        if (!m_ringRoot) return;

        auto ringConfig = P3DUI::ElementConfig::Default("relocate_ring");
        ringConfig.texturePath = "textures\\VRSexMenu\\relocate-ring.dds";
        ringConfig.scale = 12.0f;
        ringConfig.rotationRoll = 90.0f;  // icons stand upright, this lays it on the ground
        ringConfig.smoothingFactor = 60.0f;
        if (auto* ring = api->CreateElement(ringConfig)) m_ringRoot->AddChild(ring);

        auto textConfig = P3DUI::TextConfig::Default("relocate_help");
        textConfig.text = L"Trigger: move here   Grip: cancel";
        textConfig.scale = 5.0f;
        textConfig.facingMode = P3DUI::FacingMode::Full;
        if (auto* text = api->CreateText(textConfig)) {
            m_ringRoot->AddChild(text);
            text->SetLocalPosition(0.0f, 0.0f, 25.0f);
        }
    }

    if (spot) m_ringRoot->SetLocalPosition(spot->x, spot->y, spot->z + 4.0f);
    if (m_ringRoot->IsVisible() != spot.has_value()) m_ringRoot->SetVisible(spot.has_value());
}

void SceneRelocator::OnFrame()
{
    if (!m_aiming) return;

    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* nodes = player ? player->GetVRNodeData() : nullptr;
    auto* hand = !nodes ? nullptr : m_isLeftHand ? nodes->LeftWandNode.get() : nodes->RightWandNode.get();
    if (!hand || MenuChecker::IsGameStopped()) {
        HideVisuals();
        return;
    }

    const RE::NiPoint3 origin = hand->world.translate;
    const auto& rotation = hand->world.rotate.entry;
    RE::NiPoint3 direction{ rotation[0][1], rotation[1][1], rotation[2][1] };
    direction.Unitize();

    const auto hit = CastRay(origin, direction, kMaxDistance);
    const auto spot = FindSpot(hit);

    switch (m_request.exchange(Request::None)) {
    case Request::Cancel:
        spdlog::info("SceneRelocator: Cancelled");
        StopAiming();
        return;
    case Request::Confirm:
        if (spot) {
            MoveScene(m_threadId, *spot);
            StopAiming();
            return;
        }
        break;
    default:
        break;
    }

    AimBeam::Show(origin, hit ? hit->point : origin + direction * kMaxDistance, spot.has_value());
    ShowRing(spot);
}

void SceneRelocator::MoveScene(int32_t threadId, const RE::NiPoint3& spot)
{
    auto* tracker = ThreadTracker::GetSingleton();
    const std::string sceneId = tracker->GetCurrentSceneId(threadId);
    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* markerBase = RE::TESForm::LookupByID<RE::TESBoundObject>(kXMarker);
    auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
    // Without a scene OStim would pick a random one
    if (sceneId.empty() || !markerBase || !vm) {
        spdlog::error("SceneRelocator: Thread {} cannot be moved, its scene is '{}'", threadId, sceneId);
        return;
    }

    const float heading = GetSceneHeading(threadId, tracker->GetThreadActors(threadId));
    // A new one each time: OStim ignores furniture it already has
    auto marker = player->PlaceObjectAtMe(markerBase, false);
    if (!marker) {
        spdlog::error("SceneRelocator: No marker could be placed");
        return;
    }
    marker->formFlags |= RE::TESForm::RecordFlags::kTemporary;  // not into the save
    marker->SetPosition(spot);
    marker->SetAngle({ 0.0f, 0.0f, heading });

    auto args = RE::MakeFunctionArguments(static_cast<int32_t>(threadId),
        static_cast<RE::TESObjectREFR*>(marker.get()), RE::BSFixedString(sceneId));
    RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> noCallback;
    if (!vm->DispatchStaticCall("OThread", "ChangeFurniture", args, noCallback)) {
        spdlog::error("SceneRelocator: OThread.ChangeFurniture could not be called");
        delete args;
        DeleteMarker(marker->GetHandle());
        return;
    }

    spdlog::info("SceneRelocator: Moving thread {} ('{}') to {:.0f}, {:.0f}, {:.0f}",
        threadId, sceneId, spot.x, spot.y, spot.z);

    auto& current = m_markers[threadId];
    const auto previous = std::exchange(current, marker->GetHandle());
    if (previous) {
        // OStim still lets go of the old one, behind a fade of up to a second
        std::thread([previous] {
            std::this_thread::sleep_for(5s);
            SKSE::GetTaskInterface()->AddTask([previous] { DeleteMarker(previous); });
        }).detach();
    }
}

void SceneRelocator::OnFurnitureChanged(int32_t threadId)
{
    const auto entry = m_markers.find(threadId);
    const auto marker = entry != m_markers.end() ? entry->second.get() : nullptr;
    if (!marker) return;  // not one of ours

    // The scene has moved but, playing the same animation, OStim left the actors
    // where they were. Setting an alignment again, unchanged, places them.
    const uint32_t count = g_ostim->GetActorCount(threadId);
    for (uint32_t i = 0; i < count; ++i) {
        OstimNG_API::Thread::ActorAlignmentData alignment{};
        if (g_ostim->GetActorAlignment(threadId, i, &alignment)) {
            g_ostim->SetActorAlignment(threadId, i, &alignment);
        }
    }

    // In first person the player has to come along. In third person they stay
    // where they watch from.
    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* vr = OstimVRApi::GetSingleton();
    if (ThreadTracker::GetSingleton()->GetThreadForActor(player) == threadId && vr->IsFirstPerson()) {
        player->SetPosition(marker->GetPosition(), true);
        vr->SwitchCamera(true);
    }
    spdlog::info("SceneRelocator: Thread {} moved, {} actors aligned", threadId, count);
}

void SceneRelocator::OnThreadEnded(int32_t threadId)
{
    SKSE::GetTaskInterface()->AddTask([this, threadId] {
        if (m_threadId == threadId) CancelAiming();
        if (auto entry = m_markers.extract(threadId)) DeleteMarker(entry.mapped());
    });
}
