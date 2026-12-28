#pragma once

#include "../InputManager.h"
#include <RE/Skyrim.h>
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>

namespace P3DUI {
    struct Root;
    struct Element;
}

/// Moves a running scene to a place the player points at.
///
/// The hand gets a beam and the spot under it a ring. The trigger moves the
/// scene there, grip or B leaves it where it is.
///
/// OStim has no call to move a scene, but it aligns the actors to the scene's
/// furniture and lets that be changed. So an invisible marker is put at the spot
/// and becomes the furniture. The animation goes on.
class SceneRelocator
{
public:
    static SceneRelocator* GetSingleton()
    {
        static SceneRelocator instance;
        return &instance;
    }

    /// Call at kDataLoaded, after the InputManager.
    void Initialize();

    /// False when OStim is too old to be told to align its actors again.
    bool IsAvailable() const { return m_available; }

    /// @param onDone Called on the main thread when aiming ends, however it does
    void StartAiming(int32_t threadId, bool isLeftHand, std::function<void()> onDone);
    void CancelAiming();
    bool IsAiming() const { return m_aiming; }

    /// Forget everything. For when another save is loaded.
    void Reset();

    /// Every frame, on the main thread.
    void OnFrame();

    /// OStim has given a scene its new furniture.
    void OnFurnitureChanged(int32_t threadId);

private:
    enum class Request { None, Confirm, Cancel };

    bool OnButton(bool isLeft, bool isReleased, vr::EVRButtonId buttonId);
    void StopAiming();
    void HideVisuals();
    void ShowRing(const std::optional<RE::NiPoint3>& spot);
    void MoveScene(int32_t threadId, const RE::NiPoint3& spot);
    void OnThreadEnded(int32_t threadId);

    bool m_available = false;
    int32_t m_threadId = -1;
    bool m_isLeftHand = false;
    std::function<void()> m_onDone;

    // Written by the controller hook, which may not be the main thread
    std::atomic<bool> m_aiming = false;
    std::atomic<Request> m_request = Request::None;

    P3DUI::Root* m_ringRoot = nullptr;

    // The marker each moved scene stands on
    std::unordered_map<int32_t, RE::ObjectRefHandle> m_markers;
};
