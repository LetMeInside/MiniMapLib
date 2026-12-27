// Implements checked native delegates from qualified external ABI facts.
// Engine-mandated bridge definitions dispatch through one immutable package binding context.
#include "UnrealExternalPackageLoadRequest.h"

#if defined(MINIMAPLIB_UNREAL_ADAPTER_EXTERNAL)
#include <Unreal/Compatibility/PackageLoadUEConfiguration.h>
#include "UObject/UObjectGlobals.h"
#include "Misc/PackagePath.h"

#include <MiniMapLib/Services/Log.h>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <chrono>
#endif
#include <Unreal/PackageLoading/External/UnrealExternalPreloadWorldTypeAssociation.h>

#include <cstdlib>
#include <exception>
#include <type_traits>
#include <utility>
#include <algorithm>

using MiniMapLib::Services::Map::Terrain::Native::UnrealExternalPackageLoadRequest;
using MiniMapLib::Services::Map::Terrain::Native::ExternalPackageLoadBindings;
using MiniMapLib::Services::Map::Terrain::Native::ExternalPackageLoadHostAccess;
using MiniMapLib::Services::Map::Terrain::Native::UnrealExternalPreloadWorldTypeAssociation;

// Select the exact genuine overload only after UE has defined its enum and checked delegate.
using NativePackageLoad = decltype(static_cast<int32 (*)(const FPackagePath&, FName,
    FLoadPackageAsyncDelegate, EPackageFlags, int32, TAsyncLoadPriority,
    const FLinkerInstancingContext*, uint32)>(&::LoadPackageAsync));

static_assert(sizeof(FName) == 8 && alignof(FName) == 4);
static_assert(sizeof(FPackagePath) == 12 && alignof(FPackagePath) == 4);
static_assert(sizeof(FDelegateAllocation) == 16 && alignof(FDelegateAllocation) == 8);
static_assert(offsetof(FDelegateAllocation, DelegateSize) == 8);
static_assert(sizeof(FMRSWRecursiveAccessDetector) == 8);
static_assert(sizeof(TDelegateAccessHandlerBase<FNotThreadSafeDelegateMode>) == 8);
static_assert(sizeof(FMRSWRecursiveAccessDetector::FDestructionSentinel) == 24);
static_assert(offsetof(FMRSWRecursiveAccessDetector::FDestructionSentinel, Accessor) == 8);
static_assert(offsetof(FMRSWRecursiveAccessDetector::FDestructionSentinel, bDestroyed) == 16);
static_assert(sizeof(TDelegateBase<FNotThreadSafeDelegateMode>) == 24);
static_assert(sizeof(FLoadPackageAsyncDelegate) == 24 && alignof(FLoadPackageAsyncDelegate) == 8);
static_assert(sizeof(FDelegateHandle) == 8 && sizeof(EAsyncLoadingResult::Type) == 1);
static_assert(std::is_same_v<FDefaultDelegateUserPolicy::FThreadSafetyMode, FNotThreadSafeDelegateMode>);
static_assert(sizeof(EPackageFlags) == sizeof(uint32));
static_assert(WITH_CASE_PRESERVING_NAME == 0 && UE_FNAME_OUTLINE_NUMBER == 0);
static_assert(UE_WITH_REMOTE_OBJECT_HANDLE == 0);
static_assert(UE_ENABLE_ARRAY_SLACK_TRACKING == 0);

/** Implements the actual UE-declared allocation symbol; native allocation owns its allocator bookkeeping. */
void* UE::Core::Private::DelegateAllocate(size_t size, FDelegateAllocation& allocation)
{
    return UnrealExternalPackageLoadRequest::RequireNativeBindings().allocate(size, allocation);
}

/** Generates native-global unique delegate IDs rather than maintaining a plugin-local counter. */
uint64 FDelegateHandle::GenerateNewID()
{
    return UnrealExternalPackageLoadRequest::RequireNativeBindings().generateHandle();
}

/** Uses the exact engine-owned TLS container; no private substitute TLS stack is constructed. */
auto FMRSWRecursiveAccessDetector::GetReadersTls() -> FReadersTls&
{
    static_assert(sizeof(FReadersTls) == 80 && alignof(FReadersTls) == 8);
    static_assert(sizeof(FReadersTls::ElementType) == 16);
    return *static_cast<FReadersTls*>(UnrealExternalPackageLoadRequest::RequireNativeBindings().readersTls());
}

/** Shares destruction sentinels across plugin-inline and native delegate operations. */
auto FMRSWRecursiveAccessDetector::GetDestructionSentinelStackTls() -> FDestructionSentinelStackTls&
{
    static_assert(sizeof(FDestructionSentinelStackTls) == 48 && alignof(FDestructionSentinelStackTls) == 8);
    return *static_cast<FDestructionSentinelStackTls*>(
        UnrealExternalPackageLoadRequest::RequireNativeBindings().destructionTls());
}

/** Preserves the native allocator on checked detector TLS heap growth as well as delegate destruction. */
void* FMemory::Realloc(void* pointer, SIZE_T size, uint32 alignment)
{
    return UnrealExternalPackageLoadRequest::RequireNativeBindings().reallocate(pointer, size, alignment);
}

/** Uses the installed allocator's quantization policy for genuine TLS container slack calculations. */
SIZE_T FMemory::QuantizeSize(SIZE_T size, uint32 alignment)
{
    return UnrealExternalPackageLoadRequest::RequireNativeBindings().quantizeSize(size, alignment);
}

// UE declares this specialization extern template after defining its primary member inline.
// Supply its unresolved MSVC x64 linkage through a C ABI thunk, avoiding a conflicting specialization
// or local instantiation of the allocator implementation. The name is verified in the Client PDB.
#pragma comment(linker, "/alternatename:?ResizeAllocation@ForAnyElementType@?$TSizedHeapAllocator@$0CA@UFMemory@@@@QEAAXHH_K@Z=MiniMapPackageLoadResizeHeapAllocation")

/** Forwards the genuine allocator object and all three arguments using the verified Windows x64 ABI. */
extern "C" void MiniMapPackageLoadResizeHeapAllocation(void* allocator, int32 currentCount,
    int32 newCapacity, SIZE_T bytesPerElement)
{
    static_assert(sizeof(TSizedHeapAllocator<32, FMemory>::ForAnyElementType) == 8);
    static_assert(alignof(TSizedHeapAllocator<32, FMemory>::ForAnyElementType) == 8);
    static_assert(std::is_same_v<int32, std::int32_t> && std::is_same_v<SIZE_T, std::size_t>);
    UnrealExternalPackageLoadRequest::RequireNativeBindings().resizeHeapAllocation(
        allocator, currentCount, newCapacity, bytesPerElement);
}

// Preserve the exact four-argument extern-template symbol independently of the three-argument alias.
#pragma comment(linker, "/alternatename:?ResizeAllocation@ForAnyElementType@?$TSizedHeapAllocator@$0CA@UFMemory@@@@QEAAXHH_KI@Z=MiniMapPackageLoadResizeAlignedHeapAllocation")

/** Borrows the genuine allocator and forwards counts, element size, and alignment to native reallocation. */
extern "C" void MiniMapPackageLoadResizeAlignedHeapAllocation(void* allocator, int32 currentCount,
    int32 newCapacity, SIZE_T bytesPerElement, uint32 alignmentOfElement)
{
    using NativeAllocator = TSizedHeapAllocator<32, FMemory>::ForAnyElementType;
    using NativeResize = void (NativeAllocator::*)(int32, int32, SIZE_T, uint32);
    static_assert(std::is_same_v<decltype(static_cast<NativeResize>(&NativeAllocator::ResizeAllocation)),
        NativeResize>);
    static_assert(std::is_same_v<uint32, std::uint32_t>);
    static_assert(std::is_same_v<decltype(MiniMapPackageLoadResizeAlignedHeapAllocation),
        ExternalPackageLoadBindings::ResizeAlignedHeapAllocation>);
    UnrealExternalPackageLoadRequest::RequireNativeBindings().resizeAlignedHeapAllocation(
        allocator, currentCount, newCapacity, bytesPerElement, alignmentOfElement);
}

/** Forwards genuine header checks through the native va_list entry, including failure-path diagnostics. */
bool FDebug::CheckVerifyFailedImpl2(const ANSICHAR* expression, const ANSICHAR* file,
    int32 line, const TCHAR* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const bool result = UnrealExternalPackageLoadRequest::RequireNativeBindings().checkFailure(
        expression, file, line, format, arguments);
    va_end(arguments);
    return result;
}

/** Implements the UE-mandated invalid-array entry required by genuine TArray inline operations. */
void UE::Core::Private::OnInvalidArrayNum(unsigned long long count)
{
    UnrealExternalPackageLoadRequest::RequireNativeBindings().invalidArrayCount(count);
    std::abort();
}

namespace MiniMapLib::Services::Map::Terrain::Native
{
    ExternalPackageLoadBindings UnrealExternalPackageLoadRequest::_nativeBindings{};
    ExternalPackageLoadHostAccess UnrealExternalPackageLoadRequest::_hostAccess{};
    bool UnrealExternalPackageLoadRequest::_configured = false;

    /** Carries callback-owned state only; it never captures the operation or a TerrainService pointer. */
    struct UnrealExternalPackageLoadRequest::State final
    {
        FName Destination;
        UnrealExternalPreloadWorldTypeAssociation Preload;
        UPackage* Package = nullptr;
        UWorld* World = nullptr;
        ExternalPackageLoadHostAccess::ReleaseObject Release = nullptr;
        void* ReleaseContext = nullptr;
        Result Outcome = Result::Pending;
        bool Cancelled = false;
        bool Completed = false;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        std::chrono::steady_clock::time_point SubmissionStart;
        std::chrono::steady_clock::time_point CallbackStart;
#endif

        /** Releases the callback's retained package only after the owning operation acknowledges native retirement. */
        ~State()
        {
            if (World)
                Release(ReleaseContext, reinterpret_cast<UObject*>(World));
            if (Package)
                Release(ReleaseContext, reinterpret_cast<UObject*>(Package));
        }

        /** Consumes a game-thread completion and retains a late package even for cancelled logical work. */
        void Complete(const FName& name, UPackage* package, EAsyncLoadingResult::Type result)
        {
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            CallbackStart = std::chrono::steady_clock::now();
#endif
            const auto& host = UnrealExternalPackageLoadRequest::RequireHostAccess();
            if (!host.IsGameThread(host.Context))
                std::abort();
            Package = reinterpret_cast<UPackage*>(package);
            if (Package)
            {
                host.Retain(host.Context, reinterpret_cast<UObject*>(Package));
                World = static_cast<UWorld*>(host.FindWorld(host.Context, Package));
                if (World)
                    host.Retain(host.Context, reinterpret_cast<UObject*>(World));
            }
            Outcome = result == EAsyncLoadingResult::Canceled ? Result::Cancelled :
                (result == EAsyncLoadingResult::Succeeded && Package && name == Destination
                    ? Result::Succeeded : Result::Failed);
            if (Outcome == Result::Failed || (result == EAsyncLoadingResult::Succeeded && !World))
            {
                const char* nativeResultName = result == EAsyncLoadingResult::Succeeded
                    ? "Succeeded" : result == EAsyncLoadingResult::Canceled ? "Canceled" : "Other";
                const char* failureOperation = result != EAsyncLoadingResult::Succeeded
                    ? "native asynchronous package load" : !Package ? "callback package resolution" :
                    name != Destination ? "callback package identity validation" :
                    !World ? "host FindWorld callback" : "package completion validation";
                MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                    "MiniMap private world package load completion failed, operation = %s, nativeResult = %s, nativeResultValue = %u, expectedNameIndex = %u, expectedNameNumber = %u, callbackNameIndex = %u, callbackNameNumber = %u, packagePresent = %s, worldPresent = %s",
                    failureOperation,
                    nativeResultName,
                    static_cast<unsigned int>(result),
                    static_cast<unsigned int>(Destination.GetComparisonIndex().ToUnstableInt()),
                    static_cast<unsigned int>(Destination.GetNumber()),
                    static_cast<unsigned int>(name.GetComparisonIndex().ToUnstableInt()),
                    static_cast<unsigned int>(name.GetNumber()),
                    Package ? "true" : "false", World ? "true" : "false");
            }
            Completed = true;
        }
    };

    /** Installs one immutable set of qualified native facts and host callbacks for process lifetime. */
    bool UnrealExternalPackageLoadRequest::Configure(const ExternalPackageLoadBindings& bindings,
        const ExternalPackageLoadHostAccess& hostAccess)
    {
        if (!bindings.IsComplete() || !hostAccess.IsComplete())
        {
            return false;
        }
        if (!MiniMapLib::Services::LoggerRegistration::HasRegisteredLogger())
        {
            return false;
        }

        if (_configured)
        {
            return _nativeBindings.IsEquivalentTo(bindings) && _hostAccess.IsEquivalentTo(hostAccess);
        }

        _nativeBindings = bindings;
        _hostAccess = hostAccess;
        _configured = true;
        return true;
    }

    /** Returns the stable native ABI facts retained by this adapter process. */
    const ExternalPackageLoadBindings& UnrealExternalPackageLoadRequest::RequireNativeBindings()
    {
        if (!_configured || !_nativeBindings.IsComplete())
            std::abort();
        return _nativeBindings;
    }

    /** Returns the stable host callbacks retained by this adapter process. */
    const ExternalPackageLoadHostAccess& UnrealExternalPackageLoadRequest::RequireHostAccess()
    {
        if (!_configured || !_hostAccess.IsComplete())
            std::abort();
        return _hostAccess;
    }

    /** Requires game-thread, nonreentrant use; no native-memory probing occurs. */
    bool UnrealExternalPackageLoadRequest::CanEnterNative() const noexcept
    {
        const auto& host = _hostAccess;
        return !_insideNativeCall && _configured && _nativeBindings.IsComplete() && host.IsComplete() &&
            host.IsGameThread(host.Context);
    }

    /** Moves a genuine checked delegate into the verified custom-name native package overload. */
    bool UnrealExternalPackageLoadRequest::Submit(std::int32_t sourceComparisonIndex, std::uint32_t sourceNumber,
        std::int32_t instanceComparisonIndex, std::uint32_t instanceNumber)
    {
        if (_state || !CanEnterNative() ||
            (sourceComparisonIndex == instanceComparisonIndex && sourceNumber == instanceNumber) ||
            sourceComparisonIndex <= 0 || instanceComparisonIndex <= 0)
            return false;
        const auto& bindings = RequireNativeBindings();
        const FName sourceName = FName::CreateFromDisplayId(
            FNameEntryId::FromUnstableInt(sourceComparisonIndex), sourceNumber);
        const FName destinationName = FName::CreateFromDisplayId(
            FNameEntryId::FromUnstableInt(instanceComparisonIndex), instanceNumber);
        FPackagePath path;
        if (!bindings.makePath(sourceName, path))
        {
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "MiniMap private world package load submission failed, operation = MakeSourcePackagePath, sourceNameIndex = %u, sourceNameNumber = %u",
                static_cast<unsigned int>(sourceName.GetComparisonIndex().ToUnstableInt()),
                static_cast<unsigned int>(sourceName.GetNumber()));
            return false;
        }
        _state = std::make_shared<State>();
        _state->Destination = destinationName;
        const auto& host = RequireHostAccess();
        _state->Release = host.Release;
        _state->ReleaseContext = host.Context;
        if (!_state->Preload.Acquire(instanceComparisonIndex, instanceNumber))
        {
            _state->Outcome = Result::Failed;
            return false;
        }
        auto completion = FLoadPackageAsyncDelegate::CreateLambda(
            [state = _state](const FName& name, UPackage* package, EAsyncLoadingResult::Type result)
            {
                state->Complete(name, package, result);
            });
        _nativeRetired = false;
        _insideNativeCall = true;
        const auto loadPackage = reinterpret_cast<NativePackageLoad>(bindings.load);
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
        _state->SubmissionStart = std::chrono::steady_clock::now();
#endif
        _requestId = loadPackage(path, destinationName, MoveTemp(completion), PKG_None,
            INDEX_NONE, 0, nullptr, LOAD_None);
        _insideNativeCall = false;
        if (_requestId <= 0 && !_state->Completed)
        {
            _state->Outcome = Result::Failed;
            MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
                "MiniMap private world package load submission failed, operation = LoadPackageAsync, requestId = %d, destinationNameIndex = %u, destinationNameNumber = %u",
                _requestId, static_cast<unsigned int>(destinationName.GetComparisonIndex().ToUnstableInt()),
                static_cast<unsigned int>(destinationName.GetNumber()));
        }
        return _requestId > 0;
    }

    /** Cancels delivery without touching native async-loading queues or package requests. */
    void UnrealExternalPackageLoadRequest::Cancel()
    {
        if (!_state)
            return;
        if (!CanEnterNative())
            std::abort();
        if (_state)
            _state->Cancelled = true;
    }

    /** Establishes a native return boundary and proves that no engine delegate copy retains callback state. */
    bool UnrealExternalPackageLoadRequest::WaitForNativeRetirement()
    {
        if (PollNativeRetirement())
            return true;
        if (!CanEnterNative())
            return false;
        const auto& bindings = RequireNativeBindings();
        const auto suspended = *bindings.loadingSuspended;
        if (!suspended || suspended())
            return false;
        if (_requestId > 0)
        {
            _insideNativeCall = true;
            bindings.flushRequest(_requestId);
            _insideNativeCall = false;
        }
        _nativeRetired = _state.use_count() == 1 && (_requestId <= 0 || _state->Completed);
        return _nativeRetired;
    }

    /** Exposes only the explicit post-flush acknowledgement, never a completion-only guess. */
    bool UnrealExternalPackageLoadRequest::IsNativeRetired() const noexcept
    {
        return _nativeRetired;
    }

    /** Completion plus exclusive callback-state ownership acknowledges that all native delegate copies died. */
    bool UnrealExternalPackageLoadRequest::PollNativeRetirement() noexcept
    {
        if (!_nativeRetired && CanEnterNative() && _state && (_requestId <= 0 || _state->Completed) &&
            _state.use_count() == 1)
        {
            _nativeRetired = true;
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
            if (_state->Completed)
            {
                const auto retired = std::chrono::steady_clock::now();
                using Milliseconds = std::chrono::duration<double, std::milli>;
                const auto& host = RequireHostAccess();
                MiniMapLib::Services::Logf( MiniMapLib::Services::Level::Info,
                    "MiniMap: terrain root timing request=%d submitToCallbackMs=%.2f callbackToDelegateRetirementMs=%.2f",
                    _requestId, Milliseconds(_state->CallbackStart - _state->SubmissionStart).count(),
                    Milliseconds(retired - _state->CallbackStart).count());
            }
#endif
        }
        return _nativeRetired;
    }

    /** Borrows the extra retained package until the owner destroys this retired operation. */
    MiniMapLib::Services::Map::Terrain::Native::PackageHandle UnrealExternalPackageLoadRequest::GetRetainedPackage() const noexcept
    {
        return _nativeRetired && _state
            ? PackageHandle::FromOpaque(_state->Package)
            : MiniMapLib::Services::Map::Terrain::Native::PackageHandle{};
    }

    /** A package root alone does not promise cooked export residency; completion retained this world explicitly. */
    MiniMapLib::Services::Map::Terrain::Native::WorldHandle UnrealExternalPackageLoadRequest::GetRetainedWorld() const noexcept
    {
        return _nativeRetired && _state
            ? WorldHandle::FromOpaque(_state->World)
            : MiniMapLib::Services::Map::Terrain::Native::WorldHandle{};
    }

    /** Adopts the existing native reference, avoiding a second package owner after callback destruction. */
    bool UnrealExternalPackageLoadRequest::TransferRetainedObjects(
        MiniMapLib::Services::Map::Terrain::Native::RetainedPackageObjects& objects,
        const MiniMapLib::Services::Map::Terrain::Native::ObjectOwnershipAccess&)
    {
        if (!_nativeRetired || !CanEnterNative() || !_state || !_state->Package)
            return false;
        objects = {
            PackageHandle::FromOpaque(_state->Package),
            WorldHandle::FromOpaque(_state->World)};
        _state->Package = nullptr;
        _state->World = nullptr;
        return true;
    }

    /** Keeps cancellation/failure distinct from native callback and delegate lifetime. */
    UnrealExternalPackageLoadRequest::Result UnrealExternalPackageLoadRequest::GetResult() const noexcept
    {
        if (!_state)
            return Result::Pending;
        return _state->Cancelled ? Result::Cancelled : _state->Outcome;
    }

    /** Forbids destroying code/state with native debt; successful destruction releases the package once. */
    UnrealExternalPackageLoadRequest::~UnrealExternalPackageLoadRequest()
    {
        if (!_nativeRetired || (_state && !CanEnterNative()))
            std::terminate();
        if (_state && !_state->Preload.Release())
            std::terminate();
    }
}
#endif
