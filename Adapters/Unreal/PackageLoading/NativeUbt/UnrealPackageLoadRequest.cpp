// Implements callback-owned asynchronous loading for one unique package instance.
#if defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
#include "UnrealPackageLoadRequest.h"

#include "Engine/World.h"
#include "Misc/PackagePath.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

#include <MiniMapLib/Services/Log.h>
#include <limits>
#include <exception>
#include <utility>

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

    /** Resolves the authored source and the distinct destination for one private load. */
    static bool ResolveNamesAndSourcePath(std::int32_t sourceComparisonIndex, std::uint32_t sourceNumber,
        std::int32_t instanceComparisonIndex, std::uint32_t instanceNumber,
        FName& destinationName, FPackagePath& sourcePath)
    {
        FName sourceName;
        if (!MakeName(sourceComparisonIndex, sourceNumber, sourceName) ||
            !MakeName(instanceComparisonIndex, instanceNumber, destinationName) ||
            sourceName == destinationName)
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "MiniMap private world package load submission failed, operation = ResolvePackageNames, sourceNameIndex = %d, sourceNameNumber = %u, destinationNameIndex = %d, destinationNameNumber = %u, reason = source and destination must be valid distinct native names",
                sourceComparisonIndex, sourceNumber, instanceComparisonIndex, instanceNumber);
            return false;
        }
        if (!FPackagePath::TryFromPackageName(sourceName, sourcePath))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "MiniMap private world package load submission failed, operation = TryFromPackageName, sourceNameIndex = %u, sourceNameNumber = %u",
                static_cast<unsigned int>(sourceName.GetComparisonIndex().ToUnstableInt()),
                static_cast<unsigned int>(sourceName.GetNumber()));
            return false;
        }
        return true;
    }

    /** Records a failed native completion condition with the callback identities still in scope. */
    void LogCompletionFailure(const char* operation, FName packageName, UPackage* package,
        EAsyncLoadingResult::Type nativeResult, const char* reason) const
    {
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "MiniMap private world package load completion failed, operation = %s, nativeResult = %u, expectedNameIndex = %u, expectedNameNumber = %u, callbackNameIndex = %u, callbackNameNumber = %u, package = %p, world = %p, reason = %s",
            operation, static_cast<unsigned int>(nativeResult),
            static_cast<unsigned int>(_destinationName.GetComparisonIndex().ToUnstableInt()),
            static_cast<unsigned int>(_destinationName.GetNumber()),
            static_cast<unsigned int>(packageName.GetComparisonIndex().ToUnstableInt()),
            static_cast<unsigned int>(packageName.GetNumber()), static_cast<void*>(package),
            static_cast<void*>(_world.Get()), reason);
    }

    /** Retains only callback-supplied package objects and resolves UWorld within that package. */
    void CompletePackageLoad(const FName& packageName, UPackage* package,
        EAsyncLoadingResult::Type nativeResult)
    {
        if (package)
        {
            _package.Reset(package);
            _world.Reset(UWorld::FindWorldInPackage(package));
        }
        const bool succeeded = nativeResult == EAsyncLoadingResult::Succeeded &&
            package && packageName == _destinationName && _world.Get();
        _result = nativeResult == EAsyncLoadingResult::Canceled
            ? PackageLoadResult::Cancelled
            : (succeeded ? PackageLoadResult::Succeeded : PackageLoadResult::Failed);
        if (_result == PackageLoadResult::Failed && !_cancelled)
        {
            if (nativeResult != EAsyncLoadingResult::Succeeded)
                LogCompletionFailure("LoadPackageAsync", packageName, package, nativeResult, "native result was not Succeeded");
            if (packageName != _destinationName)
                LogCompletionFailure("ValidateCallbackPackageName", packageName, package, nativeResult, "callback destination name differed");
            if (!package)
                LogCompletionFailure("ResolveCallbackPackage", packageName, package, nativeResult, "callback package was null");
            else if (!_world.Get())
                LogCompletionFailure("FindWorldInPackage", packageName, package, nativeResult, "callback package had no world");
        }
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
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "MiniMap private world package load submission failed, operation = Submit, requestPresent = %u, gameThread = %u",
            static_cast<unsigned>(_state != nullptr), static_cast<unsigned>(IsInGameThread()));
        return false;
    }
    FName destinationName;
    FPackagePath sourcePath;
    if (!State::ResolveNamesAndSourcePath(sourceComparisonIndex, sourceNumber,
            instanceComparisonIndex, instanceNumber, destinationName, sourcePath))
        return false;

    if (const auto* existingType = UWorld::WorldTypePreLoadMap.Find(destinationName))
    {
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "MiniMap private world package load submission failed, operation = AssociatePreloadWorldType, destinationNameIndex = %d, destinationNameNumber = %u, existingWorldType = %u, reason = expected an unassociated private destination",
            instanceComparisonIndex, instanceNumber, static_cast<unsigned>(*existingType));
        return false;
    }

    auto state = std::make_shared<State>();
    state->_destinationName = destinationName;
    const auto completion = FLoadPackageAsyncDelegate::CreateLambda(
        [state](const FName& packageName, UPackage* package, EAsyncLoadingResult::Type result)
        {
            state->CompletePackageLoad(packageName, package, result);
        });
    UWorld::WorldTypePreLoadMap.Add(destinationName, EWorldType::GamePreview);
    _state = std::move(state);
    _nativeRetired = false;
    _requestId = LoadPackageAsync(sourcePath, destinationName, completion,
        PKG_None, INDEX_NONE, 0, nullptr, LOAD_None);
    if (_requestId <= 0)
    {
        _state->_result = PackageLoadResult::Failed;
        _state->_completed = true;
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "MiniMap private world package load submission failed, operation = LoadPackageAsync, requestId = %d, destinationNameIndex = %u, destinationNameNumber = %u",
            _requestId, static_cast<unsigned int>(destinationName.GetComparisonIndex().ToUnstableInt()),
            static_cast<unsigned int>(destinationName.GetNumber()));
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
    const auto* type = UWorld::WorldTypePreLoadMap.Find(_state->_destinationName);
    if (type && *type == EWorldType::GamePreview)
    {
        UWorld::WorldTypePreLoadMap.Remove(_state->_destinationName);
    }
    else
    {
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "MiniMap private world package retirement failed, operation = ReleasePreloadWorldType, destinationNameIndex = %u, destinationNameNumber = %u, observedWorldType = %d, expectedWorldType = %u",
            static_cast<unsigned>(_state->_destinationName.GetComparisonIndex().ToUnstableInt()),
            static_cast<unsigned>(_state->_destinationName.GetNumber()),
            type ? static_cast<int>(*type) : -1, static_cast<unsigned>(EWorldType::GamePreview));
        _state->_result = PackageLoadResult::Failed;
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
        !ownership.Retain || !ownership.Release)
    {
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "MiniMap private world package transfer failed, operation = TransferRetainedObjects, retired = %u, statePresent = %u, alreadyTransferred = %u, packagePresent = %u, worldPresent = %u, retainBound = %u, releaseBound = %u",
            static_cast<unsigned>(_nativeRetired), static_cast<unsigned>(_state != nullptr),
            static_cast<unsigned>(_state && _state->_transferred),
            static_cast<unsigned>(_state && _state->_package.Get()), static_cast<unsigned>(_state && _state->_world.Get()),
            static_cast<unsigned>(ownership.Retain != nullptr), static_cast<unsigned>(ownership.Release != nullptr));
        return false;
    }
    auto* package = _state->_package.Get();
    auto* world = _state->_world.Get();
    const auto packageObject = MiniMapLib::Services::Map::Terrain::Native::ObjectHandleBase::FromOpaque(package);
    const auto worldObject = MiniMapLib::Services::Map::Terrain::Native::ObjectHandleBase::FromOpaque(world);
    bool retainedPackage = false;
    try
    {
        ownership.Retain(ownership.Context, packageObject);
        retainedPackage = true;
        ownership.Retain(ownership.Context, worldObject);
    }
    catch (...)
    {
        MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
            "MiniMap private world package transfer failed, operation = %s, package = %p, world = %p, reason = retain threw",
            retainedPackage ? "RetainWorld" : "RetainPackage", static_cast<void*>(package), static_cast<void*>(world));
        if (retainedPackage)
            ownership.Release(ownership.Context, packageObject);
        return false;
    }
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
