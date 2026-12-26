// Provides member-pointer access to the protected Unreal GPU readback fence.
#pragma once

#include <Unreal/Compatibility/UnrealAdapterIntegration.h>
#if defined(MINIMAPLIB_UNREAL_ADAPTER_EXTERNAL)
#include <Unreal/Compatibility/ReadbackUEConfiguration.h>
#include <Generated/Unreal/RHIGPUReadbackCompat.h>
#else
#include <RHIGPUReadback.h>
#endif

namespace MiniMapLib::Services::Map::Native
{
    /** Reads the genuine base readback fence without adding fields or constructing an object. */
    class ReadbackFenceAccessor final : public FRHIGPUMemoryReadback
    {
    public:
        /** Returns the existing protected fence used as positive GPU completion evidence. */
        static FGPUFenceRHIRef& GetFenceReference(FRHIGPUMemoryReadback& readback)
        {
            static constexpr auto fenceMember = &ReadbackFenceAccessor::Fence;
            return readback.*fenceMember;
        }

    private:
        /** The helper names an inherited protected member and has no instances. */
        ReadbackFenceAccessor() = delete;
    };
}
