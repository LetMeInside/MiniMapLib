// Acquires the independently owned RHI reference from a borrowed Unreal render-target resource.
#include <MiniMapLib/Services/Map/Native/RHITextureAcquisition.h>
#include <MiniMapLib/Services/Log.h>

namespace MiniMapLib::Services::Map::Native
{
    /** Delegates native ownership creation to the selected host on the caller's render thread. */
    bool RHITextureAcquisition::Acquire(void* renderTargetResource,
        const NativeTextureAccess& access, NativeTextureReference& reference) noexcept
    {
        if (reference.Owner || reference.Texture || !renderTargetResource || !access.IsComplete())
            return false;

        const bool callbackAccepted = access.Acquire(access.Context, renderTargetResource, reference);
        if (!callbackAccepted || !reference.Owner || !reference.Texture)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "Native texture acquisition failed, operation = AcquireTextureReference, callbackAccepted = %u, ownerAvailable = %u, textureAvailable = %u",
                callbackAccepted ? 1u : 0u, reference.Owner ? 1u : 0u, reference.Texture ? 1u : 0u);
            if (reference.Owner)
                Release(access, reference);
            else
            {
                reference.Texture = nullptr;
            }
            return false;
        }

        return true;
    }

    /** Returns the native smart reference through its creating host after all GPU use has retired. */
    void RHITextureAcquisition::Release(const NativeTextureAccess& access,
        NativeTextureReference& reference) noexcept
    {
        if (!access.Release)
            return;

        if (reference.Owner)
            access.Release(access.Context, reference);

        reference.Owner = nullptr;
        reference.Texture = nullptr;
    }
}
