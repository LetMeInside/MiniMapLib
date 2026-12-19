/**
 * @file ICaptureExecutor.h
 * Defines the narrow request-queue seam between reusable sprite scheduling and
 * the service-owned capture executor implementation.
 */
#pragma once

#include "CaptureRequest.h"
#include "../Scheduling/SpriteFeedbackQueue.h"
#include "../Scheduling/SpriteRequestQueue.h"

namespace MiniMapLib::Services::Map::Buildings::Capture
{
	/**
	 * Executes already-owned sprite capture requests and reports their terminal
	 * feedback without exposing native capture resources to the reusable scheduler.
	 * The BuildingMap service owns the implementation; host lifecycle code may
	 * retain a borrowed pointer only while that service remains alive.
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
