// Defines fixed-size diagnostic values returned by the Building service.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
#include <MiniMapLib/Services/Map/Buildings/BuildingMapPerformanceDiagnostics.h>
#endif

namespace MiniMapLib::Services::Map::Buildings
{
	/** Numeric capture pipeline evidence for one due diagnostic interval. */
	struct BuildingCaptureDiagnosticsSnapshot final
	{
		/** Repeated elapsed wall-time aggregate; MeanMs is derived by the reporter. */
		struct Duration
		{
			std::uint64_t Samples = 0;
			double TotalMs = 0.0;
			double MaxMs = 0.0;
			void Add(double elapsedMs) noexcept
			{
				++Samples;
				TotalMs += elapsedMs;
				if (elapsedMs > MaxMs)
				{
					MaxMs = elapsedMs;
				}
			}
		};

		double IntervalMs = 0.0;
		Duration AcceptedRequestLifetime;
		Duration ActiveAdvance;
		Duration PrivateWorldPreparation;
		Duration SubjectPreparation;
		Duration CaptureSceneSubmission;
		std::array<std::uint64_t, 4> AcceptanceStatusCounts{};
		std::array<std::uint64_t, 3> CaptureSubmissionAttempts{};
		std::array<std::uint64_t, 3> CaptureSubmissionSuccesses{};
		Duration HdrReadbackStart;
		Duration HdrReadbackAdvance;
		Duration FinalReadbackStart;
		Duration FinalReadbackAdvance;
		std::array<std::uint64_t, 4> HdrReadbackStatusCounts{};
		std::array<std::uint64_t, 4> FinalReadbackStatusCounts{};
		Duration HdrReadbackCompletion;
		Duration FinalReadbackCompletion;
		Duration FinalCaptureProcessing;
		Duration SpriteProcessing;
		std::array<std::uint64_t, 4> SpriteProcessingStatusCounts{};
		Duration AdvanceRetirement;
		Duration SubmittedSceneRetirement;
		Duration RequestResourceRetirement;
		std::array<std::uint64_t, 3> TerminalFeedbackOutcomeCounts{};
		std::array<std::uint64_t, 8> TerminalFailureCounts{};
	};

#if MINIMAP_DEVELOPMENT_DIAGNOSTICS
	/** Numeric interval report for Building Section scheduling and image publication. */
	struct BuildingSectionSchedulingDiagnosticsSnapshot final
	{
		struct Duration
		{
			std::uint64_t Samples = 0;
			double TotalMs = 0.0;
			double MaxMs = 0.0;
			void Add(double elapsedMs) noexcept
			{
				++Samples;
				TotalMs += elapsedMs;
				if (elapsedMs > MaxMs)
				{
					MaxMs = elapsedMs;
				}
			}
		};
		struct WorstSectionSlice
		{
			bool Present = false;
			std::int64_t GridX = 0;
			std::int64_t GridY = 0;
			double ElapsedMs = 0.0;
			std::size_t WorkUnitsConsumed = 0;
			std::uint8_t AdvancementState = 0;
			BuildingMapPerformanceDiagnostics::PreparationVisitAttribution TaggedOperations;
		};
		double IntervalMs = 0.0;
		Duration CoordinatorAdvancement;
		Duration SpriteAcquisitionAdvancement;
		Duration SourceSelection;
		Duration SectionSlice;
		Duration ScenePreparation;
		Duration NumericalRendering;
		Duration DestinationConstruction;
		Duration OrdinarySprites;
		Duration OcclusionIndexPreparation;
		Duration SplineDrawing;
		Duration OverlaySprites;
		Duration DestinationFinalization;
		Duration TransparencyCheck;
		Duration ImageAdoption;
		std::uint64_t AdvancementCalls = 0;
		std::uint64_t SectionSlicesAttempted = 0;
		std::uint64_t WorkUnitsConsumed = 0;
		std::uint64_t PendingResults = 0;
		std::uint64_t WaitingForResourcesResults = 0;
		std::uint64_t RestartRequiredResults = 0;
		std::uint64_t AttemptFinishedResults = 0;
		std::uint64_t SuccessfulImageCommits = 0;
		std::uint64_t SuccessfulEmptyCommits = 0;
		std::uint64_t FailedTerminalAttempts = 0;
		std::uint64_t CumulativeAllowanceCrossingEvents = 0;
		std::uint64_t CumulativeExecutionOverrunEvents = 0;
		double CumulativeExecutionOverrunMs = 0.0;
		double MaximumCumulativeExecutionOverrunMs = 0.0;
		std::uint64_t InteractiveAllowanceCalls = 0;
		std::uint64_t NoLongerEligibleCoordinates = 0;
		std::uint64_t SourceSelectionMisses = 0;
		std::array<std::uint64_t, 4> CommitStatusCounts{};
		std::array<std::uint64_t, 8> SceneReadinessCounts{};
		std::array<std::uint64_t, 7> NumericalStatusCounts{};
		std::uint64_t ExistingImagesRemoved = 0;
		std::uint64_t ImageChangeNotificationsSent = 0;
		WorstSectionSlice WorstSlice;
		BuildingMapPerformanceDiagnostics::PreparationVisitAttribution IntervalOperations;
	};

	/** Fixed-size numeric observations for the sprite acquisition interval. */
	struct BuildingSpriteAcquisitionDiagnosticsSnapshot final
	{
		struct Duration
		{
			std::uint64_t Samples = 0;
			double TotalMs = 0.0;
			double MaxMs = 0.0;
			void Add(double elapsedMs) noexcept
			{
				++Samples;
				TotalMs += elapsedMs;
				if (elapsedMs > MaxMs)
				{
					MaxMs = elapsedMs;
				}
			}
		};
		double IntervalMs = 0.0;
		Duration EnsureSpriteReady;
		Duration DemandSpriteLookup;
		Duration DemandDiskLoad;
		Duration EnqueueCaptureRequest;
		Duration CaptureRendererAdvance;
		Duration CaptureFeedbackDrain;
		Duration CaptureFeedbackProcessing;
		Duration CapturePayloadAdoption;
		Duration PostAdoptionLookup;
		Duration SpritePersistence;
		std::array<std::uint64_t, 4> RequirementStatusCounts{};
		std::array<std::uint64_t, 11> SpriteLookupRouteCounts{};
		std::uint64_t CapturePendingShortCircuits = 0;
		std::uint64_t MissingCpuSourceManager = 0;
		std::uint64_t QueuedCaptureRequests = 0;
		std::uint64_t UnavailableEnqueueReturns = 0;
		std::uint64_t UnmatchedFeedback = 0;
		std::array<std::uint64_t, 3> MatchedFeedbackOutcomeCounts{};
		std::array<std::uint64_t, 2> CaptureAdoptionOutcomeCounts{};
		std::uint64_t ReadinessPublications = 0;
		std::array<std::uint64_t, 4> SpritePersistenceStatusCounts{};
	};

	/** Aggregates sprite source admission, atlas publication and texture retirement. */
	struct BuildingSpriteAtlasDiagnosticsSnapshot final
	{
		struct Duration
		{
			double TotalMs = 0.0;
			void Add(double elapsedMs) noexcept
			{
				TotalMs += elapsedMs;
			}
		};
		std::uint64_t CpuSourcesAdmitted = 0;
		std::uint64_t PendingSprites = 0;
		bool PublicationPending = false;
		std::uint32_t AtlasWidth = 0;
		std::uint32_t AtlasHeight = 0;
		std::uint32_t PublishedAtlasWidth = 0;
		std::uint32_t PublishedAtlasHeight = 0;
		std::uint64_t CapacityRejectedSources = 0;
		std::uint64_t PackingCalls = 0;
		std::uint64_t AtlasGrowths = 0;
		std::uint64_t UploadAttempts = 0;
		std::uint64_t SuccessfulPublications = 0;
		std::uint64_t UnavailableUploads = 0;
		std::uint64_t RejectedPublications = 0;
		std::uint64_t OwnershipUncertainUploads = 0;
		std::uint64_t RetirementReleaseAttempts = 0;
		std::uint64_t RetirementReleaseSuccesses = 0;
		std::uint64_t RetirementReleaseFailures = 0;
		std::uint64_t RetirementOwnershipUncertain = 0;
		std::uint64_t PendingTextureRetirements = 0;
		std::uint64_t DiagnosticPngSuccesses = 0;
		std::uint64_t DiagnosticPngFailures = 0;
		std::uint64_t PublicationSequence = 0;
		Duration Packing;
		Duration Upload;
		Duration DiagnosticExport;
		Duration RetirementRelease;
	};
#endif
}
