// Declares the reusable external Unreal asynchronous package request and preload adapter.
#pragma once

#include <MiniMapLib/Services/Map/Terrain/Native/ExternalPackageLoadBindings.h>
#include <MiniMapLib/Services/Map/Terrain/Native/TerrainNativeBindings.h>
#include <MiniMapLib/Services/Log.h>
#include <memory>

namespace MiniMapLib::Services::Map::Terrain::Native
{
    /** Owns one checked-delegate package request through native completion, retirement and transfer. */
    class UnrealExternalPackageLoadRequest final : public IPackageLoadRequest
    {
    public:
        using Result = PackageLoadResult;

        /** Creates an inert request without engine allocations or package loading. */
        UnrealExternalPackageLoadRequest() = default;

        /** Requires callback retirement and preload release before destruction. */
        ~UnrealExternalPackageLoadRequest() override;

        UnrealExternalPackageLoadRequest(const UnrealExternalPackageLoadRequest&) = delete;
        UnrealExternalPackageLoadRequest& operator=(const UnrealExternalPackageLoadRequest&) = delete;

        /** Installs immutable native facts and borrows the required logger through package request retirement. */
        static bool Configure(const ExternalPackageLoadBindings& bindings,
            const ExternalPackageLoadHostAccess& hostAccess, MiniMapLib::Services::ILog& logger);

        /** Returns the stable native ABI facts retained by this adapter process. */
        static const ExternalPackageLoadBindings& RequireNativeBindings();

        /** Returns the stable host object and runtime callbacks retained by this adapter process. */
        static const ExternalPackageLoadHostAccess& RequireHostAccess();

        /** Loads an authored source package under a distinct caller-created destination identity. */
        bool Submit(std::int32_t sourceComparisonIndex, std::uint32_t sourceNumber,
            std::int32_t instanceComparisonIndex, std::uint32_t instanceNumber) override;

        /** Cancels logical result delivery without cancelling unrelated or accepted native loads. */
        void Cancel() override;

        /** Waits for this positive request only when native loading is not suspended. */
        bool WaitForNativeRetirement() override;

        /** Polls completion and exclusive callback-state ownership without forcing a load flush. */
        bool PollNativeRetirement() noexcept override;

        /** Reports acknowledged native callback retirement. */
        bool IsNativeRetired() const noexcept override;

        /** Borrows the retained package while this retired request remains alive. */
        PackageHandle GetRetainedPackage() const noexcept override;

        /** Borrows the package-scoped world found during native completion. */
        WorldHandle GetRetainedWorld() const noexcept override;

        /** Transfers retained native references into the existing session ownership contract. */
        bool TransferRetainedObjects(RetainedPackageObjects& objects,
            const ObjectOwnershipAccess& ownership) override;

        /** Reports success, failure, cancellation or pending separately from retirement. */
        Result GetResult() const noexcept override;

    private:
        struct State;

        /** Rejects non-game-thread and reentrant loader entry. */
        bool CanEnterNative() const noexcept;

        static ExternalPackageLoadBindings _nativeBindings;
        static ExternalPackageLoadHostAccess _hostAccess;
        static MiniMapLib::Services::ILog* _logger;
        static bool _configured;

        std::shared_ptr<State> _state;
        std::int32_t _requestId = 0;
        bool _nativeRetired = true;
        bool _insideNativeCall = false;
    };

}
