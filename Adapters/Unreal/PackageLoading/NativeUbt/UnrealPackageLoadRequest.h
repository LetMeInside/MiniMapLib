// Declares a reusable typed Unreal asynchronous package request carrier.
#pragma once

#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)

#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <memory>

namespace MiniMapLib::Services::Map::Terrain::Native
{
    /** Owns one unique package request and callback references through native retirement. */
    class UnrealPackageLoadRequest final : public IPackageLoadRequest
    {
    public:
        /** Creates an idle package request whose callback state remains owned through retirement. */
        UnrealPackageLoadRequest();

        /** Drains only through asynchronous completion; this carrier never flushes unrelated loads. */
        ~UnrealPackageLoadRequest() override;

        /** Submits the authored package under a caller-created private destination identity. */
        bool Submit(std::int32_t sourceComparisonIndex, std::uint32_t sourceNumber,
            std::int32_t instanceComparisonIndex, std::uint32_t instanceNumber) override;

        /** Cancels result delivery while allowing Unreal's accepted request to finish naturally. */
        void Cancel() override;

        /** Observes callback retirement without forcing completion or touching other requests. */
        bool WaitForNativeRetirement() override;

        /** Polls whether the callback state is exclusively owned by this request. */
        bool PollNativeRetirement() noexcept override;

        /** Reports whether the native completion delegate has fully released its state. */
        bool IsNativeRetired() const noexcept override;

        /** Borrows the retained package while this retired carrier remains alive. */
        PackageHandle GetRetainedPackage() const noexcept override;

        /** Borrows the package-scoped world found by native completion. */
        WorldHandle GetRetainedWorld() const noexcept override;

        /** Transfers one retained reference per non-null handle through the caller's ownership table. */
        bool TransferRetainedObjects(RetainedPackageObjects& objects,
            const ObjectOwnershipAccess& ownership) override;

        /** Reports logical outcome independently of callback retirement. */
        PackageLoadResult GetResult() const noexcept override;

    private:
        struct State;

        /** Keeps one callback state alive after the native request returns. */
        std::shared_ptr<State> _state;
        std::int32_t _requestId = -1;
        bool _nativeRetired = true;
    };
}
#endif
