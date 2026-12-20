// Defines opaque consumer-owned texture references used by library readback pipelines.
#pragma once

namespace MiniMapLib::Services::Map::Native
{
    /** Owns one consumer holder and borrows its texture pointer until explicit release on the render thread. */
    struct NativeTextureReference final
    {
        /** Creates an empty reference for one callback acquisition. */
        NativeTextureReference() = default;

        /** Prevents duplicating the consumer holder and its native reference ownership. */
        NativeTextureReference(const NativeTextureReference&) = delete;

        /** Prevents assigning over a retained consumer holder. */
        NativeTextureReference& operator=(const NativeTextureReference&) = delete;

        /** Prevents transferring ownership without its required native release callback. */
        NativeTextureReference(NativeTextureReference&&) = delete;

        /** Prevents transferring ownership without its required native release callback. */
        NativeTextureReference& operator=(NativeTextureReference&&) = delete;

        void* Owner = nullptr;
        void* Texture = nullptr;
    };

    /** Supplies engine-specific acquisition and release without exposing native smart-reference types. */
    struct NativeTextureAccess final
    {
        using AcquireFunction = bool (*)(void* context, void* renderTargetResource,
            NativeTextureReference& reference) noexcept;
        using ReleaseFunction = void (*)(void* context,
            NativeTextureReference& reference) noexcept;

        void* Context = nullptr;
        AcquireFunction Acquire = nullptr;
        ReleaseFunction Release = nullptr;

        /** Reports whether both native ownership operations are supplied. */
        bool IsComplete() const noexcept
        {
            return Acquire != nullptr && Release != nullptr;
        }
    };
}
