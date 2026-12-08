/**
 * @file ICaptureExecutor.h
 * Defines the narrow request-queue seam between reusable sprite scheduling and
 * the host-owned native capture executor.
 */
#pragma once

#include "CaptureRequest.h"
#include "../Scheduling/SpriteFeedbackQueue.h"
#include "../Scheduling/SpriteRequestQueue.h"

namespace Services::Map::Buildings::Capture
{
	/**
	 * Executes already-owned sprite capture requests and reports their terminal
	 * feedback without exposing native capture resources to the reusable scheduler.
	 * The host owns the implementation; the BuildingMap service borrows it for the
	 * same lifetime as its scheduling state.
	 */
	class ICaptureExecutor
	{
	public:
		/** Releases the interface without implicitly retiring host-native resources. */
		virtual ~ICaptureExecutor() = default;

		/** Requests the existing capture session start transition. */
		virtual bool RequestStart() noexcept = 0;

		/** Requests the existing capture session stop transition. */
		virtual void RequestStop() noexcept = 0;

		/**
		 * Advances the host's current capture operation and transfers requests and
		 * terminal feedback through their existing FIFO ownership contracts.
		 */
		virtual void AdvanceQueueDrivenCapture(
			Scheduling::SpriteRequestQueue& requestQueue,
			Scheduling::SpriteFeedbackQueue& feedbackQueue) = 0;
	};
}