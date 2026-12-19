// Defines the minimal host operations used by reusable Building sprite capture.
#pragma once

#include <MiniMapLib/Services/Map/Buildings/BuildingSpriteReadbackIntegration.h>
#include <MiniMapLib/Services/Log.h>

#include <cstddef>
#include <cstdint>
#include <array>

class AActor;
class UActorComponent;
class UClass;
class UDirectionalLightComponent;
class UObject;
class USceneCaptureComponent2D;
class USceneComponent;
class UTextureRenderTarget2D;
class UWorld;
namespace MiniMapLib::Services::Map::Buildings::Capture
{
	/** Resolved native field offsets and packed-bit masks required by Building capture. */
	struct CaptureFieldOffsets
	{
		enum class Property : std::size_t
		{
			PrimaryComponentTick, Mobility, Intensity, LightColor, PrimitiveRenderMode,
			CaptureSource, AlwaysPersistRenderingState, UseRayTracingIfEnabled, ProjectionType,
			OrthoWidth, AutoCalculateOrthoPlanes, UpdateOrthoPlanes, UseCameraHeightAsViewTarget,
			TextureTarget, CompositeMode, PostProcessBlendWeight, UseCustomProjectionMatrix,
			EnableOrthographicTiling, EnableClipPlane, RenderInMainRenderer, TargetGamma, ClearColor,
			ForwardShadingPriority, LightSourceAngle, Count
		};
		enum class BitField : std::size_t
		{
			TickCanEverTick, Replicates, AutoActivate, CanEverAffectNavigation, UseTemperature,
			AffectsWorld, CastShadows, CastStaticShadows, CastDynamicShadows, AffectTranslucentLighting,
			CaptureEveryFrame, CaptureOnMovement, MainViewFamily, MainViewResolution, MainViewCamera,
			InheritMainViewCameraPostProcessSettings, SupportsUAV, AutoGenerateMips, AtmosphereSunLight,
			PerPixelAtmosphereTransmittance, CastShadowsOnClouds, CastShadowsOnAtmosphere,
			CastCloudShadows, Count
		};
		struct ResolvedBitField
		{
			std::int32_t Offset = -1;
			std::uint8_t Mask = 0;
		};
		static constexpr std::size_t PropertyCount = static_cast<std::size_t>(Property::Count);
		static constexpr std::size_t BitFieldCount = static_cast<std::size_t>(BitField::Count);
		static_assert(PropertyCount == 24);
		static_assert(BitFieldCount == 23);
		std::array<std::int32_t, PropertyCount> Properties{};
		std::array<ResolvedBitField, BitFieldCount> BitFields{};
		bool IsValid = false;
	};

	/** Carries the existing private-world initialization values without SDK layout assumptions. */
	struct BuildingWorldInitialization final
	{
		std::uint32_t Flags = 1;
		std::uintptr_t DefaultGameMode = 0;
	};

	/** Carries the identity transform values used by deferred actor spawning. */
	struct BuildingActorSpawnTransform final
	{
		double Location[3]{};
		double RotationQuaternion[4]{0.0, 0.0, 0.0, 1.0};
		double Scale[3]{1.0, 1.0, 1.0};
	};

	/** Matches the verified SDK FColor member order while keeping policy in the library. */
	struct BuildingColor final
	{
		std::uint8_t B = 0;
		std::uint8_t G = 0;
		std::uint8_t R = 0;
		std::uint8_t A = 0;
	};

	static_assert(sizeof(BuildingColor) == 4);

	/** Matches the verified four-float SDK FLinearColor field representation. */
	struct BuildingLinearColor final
	{
		float R = 0.0f;
		float G = 0.0f;
		float B = 0.0f;
		float A = 0.0f;
	};

	static_assert(sizeof(BuildingLinearColor) == 16);
	/** Carries one show-flag name and its renderer-selected state to a synchronous host adapter. */
	struct BuildingShowFlagSetting final
	{
		const wchar_t* Name = nullptr;
		bool Enabled = false;
	};

	/** Groups exact native and generated-wrapper calls while reusable sequencing stays in the renderer.
	 * Context is borrowed. The host must keep it and every callback valid until renderer and
	 * readback retirement has completed, including callable destruction and synchronous shutdown.
	 */
	struct BuildingSpriteRendererBindings final
	{
		using AvailabilityQuery = bool (*)(void* context);
		using GameThreadQuery = bool (*)(void* context);
		using ResidentObjectLookup = bool (*)(void* context, void* classType,
			const wchar_t* objectPath, bool exact, void** object);
		using ClassIsChildOf = bool (*)(void* context, void* childClass, void* parentClass);

		using CreateWorldCallback = void* (*)(void* context, std::int32_t worldType,
			bool transactional, bool nameIsNone, std::uintptr_t outer, bool shouldHandle,
			std::int32_t worldTypeForInitialization, const BuildingWorldInitialization& values,
			bool createPhysicsScene);
		using InitializeWorldCallback = void (*)(void* context, void* world,
			const BuildingWorldInitialization& values);
		using UpdateWorldComponentsCallback = void (*)(void* context, void* world,
			bool reattach, bool updateCollision, void* contextObject);
		using CleanupWorldCallback = void (*)(void* context, void* world,
			bool sessionEnded, bool cleanupResources, std::uintptr_t objectToModify);

		using SpawnObjectCallback = void* (*)(void* context, void* objectClass, void* outer);
		using SetObjectFlagsCallback = void (*)(void* context, void* object, std::uint32_t flags);
		using RetainObjectCallback = void (*)(void* context, void* object);
		using ReleaseObjectCallback = void (*)(void* context, void* object);

		using BeginDeferredActorSpawnCallback = void* (*)(void* context, void* world, void* actorClass,
			const BuildingActorSpawnTransform& transform, bool alwaysSpawn,
			bool multiplyWithRoot);
		using FinishActorSpawningCallback = void* (*)(void* context, void* actor,
			const BuildingActorSpawnTransform& transform, bool multiplyWithRoot);
		using GetActorBoundsCallback = void (*)(void* context, const void* actor,
			double center[3], double extent[3]);
		using DestroyActorCallback = bool (*)(void* context, void* actor,
			bool netForce, bool shouldModifyLevel);

		using RegisterComponentCallback = void (*)(void* context, void* component,
			void* world, void* relativeTransform);
		using UnregisterComponentCallback = void (*)(void* context, void* component);
		using DestroyComponentCallback = void (*)(void* context, void* component,
			bool promoteChildren);

		using SetWorldLocationAndRotationCallback = void (*)(void* context, void* sceneComponent,
			const double location[3], const double rotationDegrees[3],
			bool sweep, void* sweepHitResult, bool teleport);
		using SetShowFlagSettingsCallback = void (*)(void* context, void* captureComponent,
			const BuildingShowFlagSetting* settings, std::size_t count);

		using InitializeRenderTargetCallback = void (*)(void* context, void* renderTarget,
			std::uint32_t width, std::uint32_t height, std::uint8_t format, bool forceLinearGamma);
		using GetRenderTargetResourceCallback = void* (*)(void* context, void* renderTarget);
		using CaptureSceneCallback = void (*)(void* context, void* captureComponent);

		using ConstructRenderFenceCallback = void (*)(void* context, void* storage);
		using BeginRenderFenceCallback = void (*)(void* context, void* storage, std::int32_t callsite);
		using PollRenderFenceCallback = bool (*)(void* context, const void* storage);
		using WaitRenderFenceCallback = void (*)(void* context, void* storage, bool processGameThreadTasks);
		using DestroyRenderFenceCallback = void (*)(void* context, void* storage);

		using LoggerQuery = MiniMapLib::Services::ILog* (*)(void* context);

		void* Context = nullptr;
		AvailabilityQuery IsAvailable = nullptr;
		GameThreadQuery IsGameThread = nullptr;
		ResidentObjectLookup FindResidentObject = nullptr;
		ClassIsChildOf IsClassChildOf = nullptr;
		CreateWorldCallback CreateWorld = nullptr;
		InitializeWorldCallback InitializeWorld = nullptr;
		UpdateWorldComponentsCallback UpdateWorldComponents = nullptr;
		CleanupWorldCallback CleanupWorld = nullptr;
		SpawnObjectCallback SpawnObject = nullptr;
		SetObjectFlagsCallback SetObjectFlags = nullptr;
		RetainObjectCallback RetainObject = nullptr;
		ReleaseObjectCallback ReleaseObject = nullptr;
		BeginDeferredActorSpawnCallback BeginDeferredActorSpawn = nullptr;
		FinishActorSpawningCallback FinishActorSpawning = nullptr;
		GetActorBoundsCallback GetActorBounds = nullptr;
		DestroyActorCallback DestroyActor = nullptr;
		RegisterComponentCallback RegisterComponent = nullptr;
		UnregisterComponentCallback UnregisterComponent = nullptr;
		DestroyComponentCallback DestroyComponent = nullptr;
		SetWorldLocationAndRotationCallback SetWorldLocationAndRotation = nullptr;
		SetShowFlagSettingsCallback SetShowFlagSettings = nullptr;
		InitializeRenderTargetCallback InitializeRenderTarget = nullptr;
		GetRenderTargetResourceCallback GetRenderTargetResource = nullptr;
		CaptureSceneCallback CaptureScene = nullptr;
		ConstructRenderFenceCallback ConstructRenderFence = nullptr;
		BeginRenderFenceCallback BeginRenderFence = nullptr;
		PollRenderFenceCallback PollRenderFence = nullptr;
		WaitRenderFenceCallback WaitRenderFence = nullptr;
		DestroyRenderFenceCallback DestroyRenderFence = nullptr;
		LoggerQuery GetLogger = nullptr;
		BuildingSpriteReadbackBindings Readback{};

		/** Reports that every host operation consumed by renderer progression is supplied. */
		bool IsComplete() const noexcept
		{
			return IsAvailable && IsAvailable(Context) &&
				IsGameThread && FindResidentObject && IsClassChildOf &&
				CreateWorld && InitializeWorld && UpdateWorldComponents && CleanupWorld &&
				SpawnObject && SetObjectFlags && RetainObject && ReleaseObject &&
				BeginDeferredActorSpawn && FinishActorSpawning && GetActorBounds && DestroyActor &&
				RegisterComponent && UnregisterComponent && DestroyComponent &&
				SetWorldLocationAndRotation && SetShowFlagSettings &&
				InitializeRenderTarget && GetRenderTargetResource && CaptureScene &&
				ConstructRenderFence && BeginRenderFence && PollRenderFence &&
				WaitRenderFence && DestroyRenderFence && Readback.IsComplete();
		}
	};
}
