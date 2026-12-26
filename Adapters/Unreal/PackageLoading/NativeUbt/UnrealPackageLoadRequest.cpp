// Implements callback-owned asynchronous loading for one unique package instance.
#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
#include "UnrealPackageLoadRequest.h"

#include "Engine/World.h"
#include "Misc/PackagePath.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

#include <limits>
#include <exception>

using MiniMapLib::Services::Map::Terrain::Native::PackageHandle;
using MiniMapLib::Services::Map::Terrain::Native::PackageLoadResult;
using MiniMapLib::Services::Map::Terrain::Native::ObjectOwnershipAccess;
using MiniMapLib::Services::Map::Terrain::Native::RetainedPackageObjects;
using MiniMapLib::Services::Map::Terrain::Native::WorldHandle;
using MiniMapLib::Services::Map::Terrain::Native::UnrealPackageLoadRequest;

/** Owns all strong UObject references and logical state touched by the native delegate. */
struct UnrealPackageLoadRequest::State final
{
    FName _destinationName = NAME_None;
    TStrongObjectPtr<UPackage> _package;
    TStrongObjectPtr<UWorld> _world;
    PackageLoadResult _result = PackageLoadResult::Pending;
    bool _cancelled = false;
    bool _completed = false;
    bool _transferred = false;

    /** Rebuilds the native name from process-local comparison identity without layout assumptions. */
    static bool MakeName(std::int32_t comparisonIndex, std::uint32_t number, FName& name)
    {
        if (comparisonIndex <= 0 || number > static_cast<std::uint32_t>((std::numeric_limits<std::int32_t>::max)()))
        {
            return false;
        }
        const auto entry = FNameEntryId::FromUnstableInt(static_cast<std::uint32_t>(comparisonIndex));
        name = FName(entry, entry, static_cast<std::int32_t>(number));
        return true;
    }

    /** Retains only callback-supplied package objects and resolves UWorld within that package. */
    void CompletePackageLoad(const FName& packageName, UPackage* package,
        EAsyncLoadingResult::Type nativeResult)
    {
        if (package)
        {
            _package.Reset(package);
            _world.Reset(FindObject<UWorld>(package, *package->GetName(), true));
        }
        const bool succeeded = nativeResult == EAsyncLoadingResult::Succeeded &&
            package && packageName == _destinationName && _world.Get();
        _result = nativeResult == EAsyncLoadingResult::Canceled
            ? PackageLoadResult::Cancelled
            : (succeeded ? PackageLoadResult::Succeeded : PackageLoadResult::Failed);
        _completed = true;
    }
};

/** Creates an idle native request with no package or world ownership. */
UnrealPackageLoadRequest::UnrealPackageLoadRequest() = default;

/** Requires the engine delegate to have released its callback state before destruction. */
UnrealPackageLoadRequest::~UnrealPackageLoadRequest()
{
    if (!_nativeRetired)
    {
        std::terminate();
    }
}

/** Loads one source package through the custom-name overload to create a private package identity. */
bool UnrealPackageLoadRequest::Submit(std::int32_t sourceComparisonIndex, std::uint32_t sourceNumber,
    std::int32_t instanceComparisonIndex, std::uint32_t instanceNumber)
{
    if (_state || !IsInGameThread())
    {
        return false;
    }
    FName sourceName;
    FName destinationName;
    if (!State::MakeName(sourceComparisonIndex, sourceNumber, sourceName) ||
        !State::MakeName(instanceComparisonIndex, instanceNumber, destinationName) ||
        sourceName == destinationName)
    {
        return false;
    }
    FPackagePath sourcePath;
    if (!FPackagePath::TryFromPackageName(sourceName, sourcePath))
    {
        return false;
    }

    _state = std::make_shared<State>();
    _state->_destinationName = destinationName;
    _nativeRetired = false;
    const auto completion = FLoadPackageAsyncDelegate::CreateLambda(
        [state = _state](const FName& packageName, UPackage* package, EAsyncLoadingResult::Type result)
        {
            state->CompletePackageLoad(packageName, package, result);
        });
    _requestId = LoadPackageAsync(sourcePath, destinationName, completion,
        PKG_None, INDEX_NONE, 0, nullptr, LOAD_None);
    if (_requestId <= 0)
    {
        _state->_result = PackageLoadResult::Failed;
        _state->_completed = true;
    }
    return _requestId > 0;
}

/** Records logical cancellation while preserving completion callback ownership. */
void UnrealPackageLoadRequest::Cancel()
{
    if (_state)
    {
        _state->_cancelled = true;
    }
}

/** Allows normal asynchronous completion to drain without a package queue flush. */
bool UnrealPackageLoadRequest::WaitForNativeRetirement()
{
    return PollNativeRetirement();
}

/** Acknowledges delegate retirement once callback completion and exclusive state ownership both hold. */
bool UnrealPackageLoadRequest::PollNativeRetirement() noexcept
{
    if (_nativeRetired)
    {
        return true;
    }
    if (!_state || !_state->_completed || _state.use_count() != 1)
    {
        return false;
    }
    _nativeRetired = true;
    return true;
}

/** Reports whether no native callback can still access this carrier's state. */
bool UnrealPackageLoadRequest::IsNativeRetired() const noexcept
{
    return _nativeRetired;
}

/** Borrows the callback-retained package after native retirement. */
PackageHandle UnrealPackageLoadRequest::GetRetainedPackage() const noexcept
{
    return _nativeRetired && _state
        ? PackageHandle::FromOpaque(_state->_package.Get())
        : PackageHandle{};
}

/** Borrows the package-scoped world after native retirement. */
WorldHandle UnrealPackageLoadRequest::GetRetainedWorld() const noexcept
{
    return _nativeRetired && _state
        ? WorldHandle::FromOpaque(_state->_world.Get())
        : WorldHandle{};
}

/** Retains each output handle through the session owner, then releases this carrier's strong references. */
bool UnrealPackageLoadRequest::TransferRetainedObjects(RetainedPackageObjects& objects,
    const ObjectOwnershipAccess& ownership)
{
    if (!_nativeRetired || !_state || _state->_transferred || !_state->_package.Get() || !_state->_world.Get() ||
        !ownership.Retain)
    {
        return false;
    }
    auto* package = _state->_package.Get();
    auto* world = _state->_world.Get();
    ownership.Retain(ownership.Context, MiniMapLib::Services::Map::Terrain::Native::ObjectHandleBase::FromOpaque(package));
    ownership.Retain(ownership.Context, MiniMapLib::Services::Map::Terrain::Native::ObjectHandleBase::FromOpaque(world));
    objects = {PackageHandle::FromOpaque(package), WorldHandle::FromOpaque(world)};
    _state->_transferred = true;
    _state->_package.Reset();
    _state->_world.Reset();
    return true;
}

/** Keeps cancellation distinct from a native load failure or success. */
PackageLoadResult UnrealPackageLoadRequest::GetResult() const noexcept
{
    if (!_state)
    {
        return PackageLoadResult::Pending;
    }
    return _state->_cancelled ? PackageLoadResult::Cancelled : _state->_result;
}
#endif
