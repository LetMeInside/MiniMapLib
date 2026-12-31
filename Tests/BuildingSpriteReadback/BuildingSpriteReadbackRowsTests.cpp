// Exercises the production RGBA16F row packer without an Unreal runtime.
#include <MiniMapLib/Services/Map/Buildings/Capture/BuildingSpriteReadbackPixelRows.h>
#include <MiniMapLib/Services/Map/Buildings/BuildingMapNativeIntegration.h>
#include <MiniMapLib/Services/Map/Native/NativeGpuReadbackBindings.h>
#include <MiniMapLib/Services/Textures.h>
#include <MiniMapLib/Services/Viewport.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <thread>
#include <type_traits>
#include <vector>

using BuildingBoundsCallback =
	MiniMapLib::Services::Map::Buildings::Capture::BuildingSpriteRendererBindings::GetActorBoundsCallback;
static_assert(std::is_same_v<BuildingBoundsCallback,
	bool (*)(void*, const void*, double[3], double[3])>);

class BuildingSpriteReadbackRowsTests final
{
	public:
	using PixelRows = MiniMapLib::Services::Map::Buildings::Capture::BuildingSpriteReadbackPixelRows;
	using Readiness = MiniMapLib::Services::TextureReadiness;
	using CanvasResult = MiniMapLib::Services::TexturedTriangleResult;

	/** Supplies per identity readiness values for portable contract cases. */
	class TestTextureBackend final : public MiniMapLib::Services::ITextureBackend
	{
	public:
		MiniMapLib::Services::FreeSlots ObserveFreeSlots() noexcept override
		{
			return {};
		}

		MiniMapLib::Services::UploadState UploadRGBA(std::span<const std::uint8_t>,
			MiniMapLib::Services::TextureSize, const MiniMapLib::Services::TextureRequest&,
			MiniMapLib::Services::OwnedTexture&) noexcept override
		{
			return MiniMapLib::Services::UploadState::Rejected;
		}

		MiniMapLib::Services::ReleaseState Release(
			MiniMapLib::Services::OwnedTexture&) noexcept override
		{
			return MiniMapLib::Services::ReleaseState::Empty;
		}

		bool Available() const noexcept override
		{
			return true;
		}

		Readiness ObserveReadiness(MiniMapLib::Services::Texture texture) const noexcept override
		{
			if (_observedCount < _observedTextureIds.size())
			{
				_observedTextureIds[_observedCount++] = texture.id;
			}
			return texture.id == 11 ? _atlasReadiness :
				texture.id == 12 ? _splineReadiness : Readiness::Failed;
		}

		void SetReadiness(Readiness atlas, Readiness spline) noexcept
		{
			_atlasReadiness = atlas;
			_splineReadiness = spline;
		}

		bool ObservedAtlasThenSpline() const noexcept
		{
			return _observedCount == 2 && _observedTextureIds[0] == 11 && _observedTextureIds[1] == 12;
		}

	private:
		Readiness _atlasReadiness = Readiness::Ready;
		Readiness _splineReadiness = Readiness::Ready;
		mutable std::array<std::uint64_t, 4> _observedTextureIds{};
		mutable std::size_t _observedCount = 0;
	};

	/** Returns configured synchronous batch outcomes for portable acknowledgment cases. */
	class TestCanvas final : public MiniMapLib::Services::ICanvas
	{
	public:
		MiniMapLib::Services::Vec2 WindowPosition() const override { return {}; }
		MiniMapLib::Services::Vec2 WindowSize() const override { return {}; }
		MiniMapLib::Services::Vec2 ContentAvailable() const override { return {}; }
		void ReserveContent(MiniMapLib::Services::Vec2) override {}
		MiniMapLib::Services::Vec2 MeasureText(std::string_view, bool, float) const override { return {}; }
		void PushClip(MiniMapLib::Services::DrawLayer, MiniMapLib::Services::Vec2,
			MiniMapLib::Services::Vec2, bool) override {}
		void PopClip(MiniMapLib::Services::DrawLayer) override {}
		void Image(MiniMapLib::Services::DrawLayer, MiniMapLib::Services::Texture,
			MiniMapLib::Services::Vec2, MiniMapLib::Services::Vec2, MiniMapLib::Services::Vec2,
			MiniMapLib::Services::Vec2, MiniMapLib::Services::Color) override {}
		void ImageQuad(MiniMapLib::Services::DrawLayer, MiniMapLib::Services::Texture,
			const MiniMapLib::Services::Quad&, const MiniMapLib::Services::Quad&,
			MiniMapLib::Services::Color) override {}
		CanvasResult TexturedTriangles(MiniMapLib::Services::DrawLayer,
			MiniMapLib::Services::Texture, std::span<const MiniMapLib::Services::TexturedTriangleVertex>,
			std::span<const std::uint16_t>) override
		{
			++_calls;
			return _result;
		}
		void FilledRect(MiniMapLib::Services::DrawLayer, MiniMapLib::Services::Vec2,
			MiniMapLib::Services::Vec2, MiniMapLib::Services::Color, float) override {}
		void Rect(MiniMapLib::Services::DrawLayer, MiniMapLib::Services::Vec2,
			MiniMapLib::Services::Vec2, MiniMapLib::Services::Color, float, float) override {}
		void FilledCircle(MiniMapLib::Services::DrawLayer, MiniMapLib::Services::Vec2,
			float, MiniMapLib::Services::Color, int) override {}
		void Triangle(MiniMapLib::Services::DrawLayer,
			const std::array<MiniMapLib::Services::Vec2, 3>&,
			MiniMapLib::Services::Color, float) override {}
		void FilledTriangle(MiniMapLib::Services::DrawLayer,
			const std::array<MiniMapLib::Services::Vec2, 3>&,
			MiniMapLib::Services::Color) override {}
		void Text(MiniMapLib::Services::DrawLayer, MiniMapLib::Services::Vec2,
			MiniMapLib::Services::Color, std::string_view) override {}

		void SetResult(CanvasResult result) noexcept { _result = result; }
		std::size_t Calls() const noexcept { return _calls; }

	private:
		CanvasResult _result = CanvasResult::Failed;
		std::size_t _calls = 0;
	};

	static bool Check(bool condition, const char* message)
	{
		if (!condition)
		{
			std::cerr << message << '\n';
		}
		return condition;
	}

	static void WritePixel(std::vector<std::uint8_t>& source, std::size_t row, std::size_t column,
		std::size_t pitchPixels)
	{
		const std::size_t offset = (row * pitchPixels + column) * 8u;
		for (std::size_t channel = 0; channel < 4; ++channel)
		{
			const std::uint16_t value = static_cast<std::uint16_t>(row * 1024u + column * 4u + channel);
			source[offset + channel * 2u] = static_cast<std::uint8_t>(value & 0xFFu);
			source[offset + channel * 2u + 1u] = static_cast<std::uint8_t>(value >> 8u);
		}
	}

	static std::uint16_t ExpectedPixel(std::size_t row, std::size_t column, std::size_t channel)
	{
		return static_cast<std::uint16_t>(row * 1024u + column * 4u + channel);
	}

	static bool VerifyPackedRows(std::int32_t pitchPixels)
	{
		const std::size_t bufferBytes = static_cast<std::size_t>(pitchPixels) * 256u * 8u;
		std::vector<std::uint8_t> source(bufferBytes, 0xA5u);
		for (std::size_t row = 0; row < 256; ++row)
		{
			for (std::size_t column = 0; column < 256; ++column)
			{
				WritePixel(source, row, column, static_cast<std::size_t>(pitchPixels));
			}
		}
		std::vector<std::uint16_t> output;
		if (!Check(PixelRows::CopyPackedRows(output, source.data(), pitchPixels, 256),
			"Expected valid pitched rows to copy."))
		{
			return false;
		}
		if (!Check(output.size() == 256u * 256u * 4u, "Packed output must contain exactly 256x256 RGBA16F words."))
		{
			return false;
		}
		if (!Check(output.size() * sizeof(std::uint16_t) == 256u * 256u * 8u,
			"Packed output must contain exactly 524288 bytes."))
		{
			return false;
		}
		for (const std::size_t row : {0u, 37u, 255u})
		{
			for (const std::size_t column : {0u, 113u, 255u})
			{
				for (std::size_t channel = 0; channel < 4; ++channel)
				{
					const std::size_t index = (row * 256u + column) * 4u + channel;
					if (!Check(output[index] == ExpectedPixel(row, column, channel),
						"Packed row, pixel, or channel order changed."))
					{
						return false;
					}
				}
			}
		}
		return true;
	}

	static bool VerifyInvalidDimensions()
	{
		std::vector<std::uint8_t> source(256u * 256u * 8u);
		std::vector<std::uint16_t> output;
		return Check(!PixelRows::CopyPackedRows(output, source.data(), 255, 256),
			"Insufficient row pitch must be rejected.") &&
			Check(!PixelRows::CopyPackedRows(output, source.data(), 256, 255),
				"Insufficient buffer height must be rejected.") &&
			Check(!PixelRows::CopyPackedRows(output, source.data(), 16385, 256),
				"Oversized row pitch must be rejected.") &&
			Check(!PixelRows::CopyPackedRows(output, source.data(), 256, 16385),
				"Oversized buffer height must be rejected.");
	}

	/** Creates a complete callback table with a controllable host availability observation. */
	static MiniMapLib::Services::Map::Native::NativeGpuReadbackBindings CreateCompleteBindings()
	{
		using Bindings = MiniMapLib::Services::Map::Native::NativeGpuReadbackBindings;
		Bindings bindings;
		bindings.IsAvailable = [](void*) { return _nativeAvailable.load(); };
		bindings.InitializeNativeCapture = [](void*)
		{
			_initializeCalls.fetch_add(1);
			return true;
		};
		bindings.GetTextureDescription = [](void*, void*, Bindings::GpuReadbackTextureDescription&)
		{
			return true;
		};
		bindings.ReadbackStorageSize = 1;
		bindings.ReadbackStorageAlignment = 1;
		bindings.Allocate = [](void*, std::size_t, std::uint32_t) { return static_cast<void*>(nullptr); };
		bindings.Free = [](void*, void*) {};
		bindings.ConstructReadback = [](void*, void*) { return static_cast<void*>(nullptr); };
		bindings.DestroyReadback = [](void*, void*) {};
		bindings.TransitionTexture = [](void*, void*, void*, Bindings::GpuReadbackTransition) {};
		bindings.CopyReadback = [](void*, void*, void*, void*, std::int32_t, std::int32_t,
			std::int32_t, std::uint32_t, std::int32_t, std::int32_t, std::int32_t) {};
		bindings.HasReadbackFence = [](void*, void*) { return true; };
		bindings.IsReadbackReady = [](void*, void*) { return true; };
		bindings.FlushImmediate = [](void*, void*, std::int32_t, std::int32_t) { return true; };
		bindings.WaitForGpuCopy = [](void*, void*, void*) { return true; };
		bindings.LockReadback = [](void*, void*, std::int32_t&, std::int32_t*)
		{
			return static_cast<void*>(nullptr);
		};
		bindings.UnlockReadback = [](void*, void*) {};
		bindings.SubmitRenderCommand = [](void*, const wchar_t*, std::uint32_t&,
			std::shared_ptr<void>, Bindings::RenderCommand) {};
		return bindings;
	}

	/** Keeps stable host availability valid on the readback thread and rejects real missing state. */
	static bool VerifyRenderThreadBindingAvailability()
	{
		auto bindings = CreateCompleteBindings();
		bool completeOnRenderThread = false;
		std::thread renderThread([&bindings, &completeOnRenderThread]
		{
			completeOnRenderThread = bindings.IsComplete();
		});
		renderThread.join();
		if (!Check(completeOnRenderThread,
			"Stable readback binding availability must not reject the render thread."))
		{
			return false;
		}
		if (!Check(_initializeCalls.load() == 0,
			"Readback table completeness must not run game-thread initialization."))
		{
			return false;
		}
		_nativeAvailable.store(false);
		if (!Check(!bindings.IsComplete(), "Unavailable native readback bindings must still be rejected."))
		{
			return false;
		}
		_nativeAvailable.store(true);
		bindings.CopyReadback = nullptr;
		return Check(!bindings.IsComplete(), "A missing required copy callback must still be rejected.");
	}

	/** Exercises exact identity readiness and all portable textured batch outcomes. */
	static bool VerifyPresentationContractTypes()
	{
		TestTextureBackend textures;
		textures.SetReadiness(Readiness::Pending, Readiness::Ready);
		const auto atlasReadiness = textures.ObserveReadiness({11});
		const auto splineReadiness = textures.ObserveReadiness({12});
		if (!Check(atlasReadiness == Readiness::Pending && splineReadiness == Readiness::Ready,
			"Texture readiness must preserve the state reported for each exact identity."))
		{
			return false;
		}
		if (!Check(textures.ObservedAtlasThenSpline(),
			"Texture readiness observations must retain the queried identity order."))
		{
			return false;
		}
		textures.SetReadiness(Readiness::Failed, Readiness::Ready);
		if (!Check(textures.ObserveReadiness({11}) == Readiness::Failed,
			"A failed exact texture identity must remain distinguishable from pending."))
		{
			return false;
		}
		TestCanvas canvas;
		for (const CanvasResult result : {CanvasResult::Recorded, CanvasResult::Culled, CanvasResult::Failed})
		{
			canvas.SetResult(result);
			if (!Check(canvas.TexturedTriangles({}, {}, {}, {}) == result,
				"Canvas acknowledgment must preserve Recorded, Culled, and Failed outcomes."))
			{
				return false;
			}
		}
		return Check(canvas.Calls() == 3, "Each acknowledgment outcome must represent one submitted batch.");
	}

private:
	static inline std::atomic<bool> _nativeAvailable{true};
	static inline std::atomic<int> _initializeCalls{0};
	/** The test harness owns no runtime state. */
	BuildingSpriteReadbackRowsTests() = delete;
};

int main()
{
	if (!BuildingSpriteReadbackRowsTests::VerifyPackedRows(256) ||
		!BuildingSpriteReadbackRowsTests::VerifyPackedRows(263) ||
		!BuildingSpriteReadbackRowsTests::VerifyInvalidDimensions() ||
		!BuildingSpriteReadbackRowsTests::VerifyRenderThreadBindingAvailability() ||
		!BuildingSpriteReadbackRowsTests::VerifyPresentationContractTypes())
	{
		return 1;
	}
	std::cout << "Building sprite readback and presentation contract|PASS\n";
	return 0;
}
