// Defines non-owning native object handles shared by reusable Terrain contracts.
// Handles preserve pointer identity without exposing a host SDK type or claiming validity.
#pragma once

#include <cstddef>

namespace MiniMapLib::Services::Map::Terrain::Native
{
    /** Identifies an opaque host-owned native object without owning or validating it. */
    template <typename Tag>
    class ObjectHandle final
    {
    public:
        /** Creates an empty handle. */
        constexpr ObjectHandle() noexcept = default;

        /** Wraps a borrowed object pointer without inspecting or retaining the object. */
        static constexpr ObjectHandle FromOpaque(void* value) noexcept
        {
            return ObjectHandle(value);
        }

        /** Returns the same opaque pointer supplied by the host adapter. */
        constexpr void* GetOpaque() const noexcept
        {
            return _value;
        }

        /** Reports only whether a pointer value was supplied; it does not prove validity. */
        constexpr explicit operator bool() const noexcept
        {
            return _value != nullptr;
        }

        /** Compares opaque pointer identity without dereferencing either object. */
        constexpr bool operator==(const ObjectHandle&) const noexcept = default;

    private:
        /** Stores a borrowed object pointer. */
        constexpr explicit ObjectHandle(void* value) noexcept
            : _value(value)
        {
        }

        void* _value = nullptr;
    };

    struct WorldTag;
    struct ClassTag;
    struct ObjectTag;
    struct PackageTag;
    struct WorldPartitionTag;
    struct WorldPartitionSubsystemTag;

    using WorldHandle = ObjectHandle<WorldTag>;
    using ClassHandle = ObjectHandle<ClassTag>;
    using ObjectHandleBase = ObjectHandle<ObjectTag>;
    using PackageHandle = ObjectHandle<PackageTag>;
    using WorldPartitionHandle = ObjectHandle<WorldPartitionTag>;
    using WorldPartitionSubsystemHandle = ObjectHandle<WorldPartitionSubsystemTag>;
}
