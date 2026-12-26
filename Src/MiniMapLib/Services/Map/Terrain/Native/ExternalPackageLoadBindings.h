// Defines qualified external ABI facts for reusable Unreal asynchronous package loading.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdarg>

namespace MiniMapLib::Services
{
    class ILog;
}

class FName;
class FPackagePath;
struct FDelegateAllocation;
struct FNameEntryId;

namespace MiniMapLib::Services::Map::Terrain::Native
{
    /** Carries the existing qualified external ABI addresses and layout facts for one engine profile. */
    struct ExternalPackageLoadBindings final
    {
        using Allocate = void*(std::size_t, FDelegateAllocation&);
        using GenerateHandle = std::uint64_t();
        using NativeTls = void*();
        using Reallocate = void*(void*, std::size_t, std::uint32_t);
        using QuantizeSize = std::size_t(std::size_t, std::uint32_t);
        using ResizeHeapAllocation = void(void*, std::int32_t, std::int32_t, std::size_t);
        using ResizeAlignedHeapAllocation = void(void*, std::int32_t, std::int32_t, std::size_t, std::uint32_t);
        using CheckFailure = bool(const char*, const char*, std::int32_t, const wchar_t*, std::va_list);
        using InvalidArrayCount = void(unsigned long long);
        using HashNameEntry = std::uint32_t(FNameEntryId);
        using MakePath = bool(FName, FPackagePath&);
        using FlushRequest = void(std::int32_t);
        using LoadingSuspended = bool();

        Allocate* allocate = nullptr;
        GenerateHandle* generateHandle = nullptr;
        NativeTls* readersTls = nullptr;
        NativeTls* destructionTls = nullptr;
        Reallocate* reallocate = nullptr;
        QuantizeSize* quantizeSize = nullptr;
        ResizeHeapAllocation* resizeHeapAllocation = nullptr;
        ResizeAlignedHeapAllocation* resizeAlignedHeapAllocation = nullptr;
        CheckFailure* checkFailure = nullptr;
        InvalidArrayCount* invalidArrayCount = nullptr;
        InvalidArrayCount* invalidSetCount = nullptr;
        HashNameEntry* hashNameEntry = nullptr;
        void* worldTypePreloadMap = nullptr;
        MakePath* makePath = nullptr;
        std::uintptr_t load = 0;
        FlushRequest* flushRequest = nullptr;
        LoadingSuspended* const* loadingSuspended = nullptr;

        /** Reports the first missing native fact required by delegate or package invocation. */
        const char* FirstMissingBindingName() const noexcept
        {
            if (!allocate) return "allocate";
            if (!generateHandle) return "generateHandle";
            if (!readersTls) return "readersTls";
            if (!destructionTls) return "destructionTls";
            if (!reallocate) return "reallocate";
            if (!quantizeSize) return "quantizeSize";
            if (!resizeHeapAllocation) return "resizeHeapAllocation";
            if (!resizeAlignedHeapAllocation) return "resizeAlignedHeapAllocation";
            if (!checkFailure) return "checkFailure";
            if (!invalidArrayCount) return "invalidArrayCount";
            if (!invalidSetCount) return "invalidSetCount";
            if (!hashNameEntry) return "hashNameEntry";
            if (!worldTypePreloadMap) return "worldTypePreloadMap";
            if (!makePath) return "makePath";
            if (!load) return "load";
            if (!flushRequest) return "flushRequest";
            if (!loadingSuspended) return "loadingSuspended";
            return nullptr;
        }

        /** Requires the complete checked-delegate, package-load and retirement dependency set. */
        bool IsComplete() const noexcept
        {
            return FirstMissingBindingName() == nullptr;
        }

        /** Compares every native fact so an active adapter configuration cannot be silently replaced. */
        bool IsEquivalentTo(const ExternalPackageLoadBindings& other) const noexcept
        {
            return allocate == other.allocate &&
                generateHandle == other.generateHandle &&
                readersTls == other.readersTls &&
                destructionTls == other.destructionTls &&
                reallocate == other.reallocate &&
                quantizeSize == other.quantizeSize &&
                resizeHeapAllocation == other.resizeHeapAllocation &&
                resizeAlignedHeapAllocation == other.resizeAlignedHeapAllocation &&
                checkFailure == other.checkFailure &&
                invalidArrayCount == other.invalidArrayCount &&
                invalidSetCount == other.invalidSetCount &&
                hashNameEntry == other.hashNameEntry &&
                worldTypePreloadMap == other.worldTypePreloadMap &&
                makePath == other.makePath &&
                load == other.load &&
                flushRequest == other.flushRequest &&
                loadingSuspended == other.loadingSuspended;
        }
    };

    /** Supplies host object and runtime observations while keeping game SDK types outside MiniMapLib. */
    struct ExternalPackageLoadHostAccess final
    {
        using GameThreadQuery = bool (*)(void* context);
        using GarbageCollectionQuery = bool (*)(void* context);
        using FindWorldInPackage = void* (*)(void* context, void* package);
        using RetainObject = void (*)(void* context, void* object);
        using ReleaseObject = void (*)(void* context, void* object);
        using DiagnosticLogProvider = MiniMapLib::Services::ILog* (*)(void* context);

        void* Context = nullptr;
        GameThreadQuery IsGameThread = nullptr;
        GarbageCollectionQuery IsGarbageCollectingAndLocking = nullptr;
        FindWorldInPackage FindWorld = nullptr;
        RetainObject Retain = nullptr;
        ReleaseObject Release = nullptr;
        DiagnosticLogProvider GetDiagnosticLog = nullptr;

        /** Checks the host callbacks needed to retain and retire package results. */
        bool IsComplete() const noexcept
        {
            return Context && IsGameThread && IsGarbageCollectingAndLocking && FindWorld && Retain && Release;
        }

        /** Compares host facts to prevent replacing callbacks while requests may still use them. */
        bool IsEquivalentTo(const ExternalPackageLoadHostAccess& other) const noexcept
        {
            return Context == other.Context &&
                IsGameThread == other.IsGameThread &&
                IsGarbageCollectingAndLocking == other.IsGarbageCollectingAndLocking &&
                FindWorld == other.FindWorld &&
                Retain == other.Retain &&
                Release == other.Release &&
                GetDiagnosticLog == other.GetDiagnosticLog;
        }
    };
}
