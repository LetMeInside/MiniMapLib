// Implements the general-purpose PNG utility with private WIC and COM dependencies.
#if defined(MINIMAP_BUILDING_PIPELINE)
#include <MiniMapLib/Utilities/Image/PngCodec.h>
#include <MiniMapLib/Services/Log.h>

#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <limits>
#include <utility>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace MiniMapLib::Utilities::Image::Private
{
	/** Balances one per-operation COM initialization count on the calling thread. */
	class PngCodecApartment final
	{
	public:
		/** Initializes MTA COM or observes an already selected apartment model. */
		PngCodecApartment() noexcept
			: _initializationResult(CoInitializeEx(nullptr, COINIT_MULTITHREADED)),
			  _ownsInitialization(SUCCEEDED(_initializationResult))
		{
		}

		/** Releases only the COM initialization count acquired by this instance. */
		~PngCodecApartment()
		{
			if (_ownsInitialization) CoUninitialize();
		}

		/** Returns whether the legacy codec accepts the current apartment state. */
		bool IsAvailable() const noexcept
		{
			return SUCCEEDED(_initializationResult) || _initializationResult == RPC_E_CHANGED_MODE;
		}

		/** Returns the original COM initialization HRESULT. */
		HRESULT InitializationError() const noexcept { return _initializationResult; }

	private:
		HRESULT _initializationResult;
		bool _ownsInitialization;
	};

	/** Keeps all Windows and WIC declarations inside this implementation unit. */
	class PngCodecImplementation final
	{
	public:
		using ResultStatus = PngCodec::ResultStatus;
		struct Result { ResultStatus Status; HRESULT Error; };
		static Result Decode(std::span<const std::uint8_t>, std::uint32_t, std::uint32_t,
			std::vector<std::uint8_t>&);
		static Result Encode(std::span<const std::uint8_t>, std::uint32_t, std::uint32_t,
			std::vector<std::uint8_t>&);

	private:
		static Result DecodeWithWic(std::span<const std::uint8_t>, std::uint32_t, std::uint32_t,
			std::vector<std::uint8_t>&);
		static HRESULT CreateFactory(Microsoft::WRL::ComPtr<IWICImagingFactory>&);
		static HRESULT InitializeRgbaConverter(Microsoft::WRL::ComPtr<IWICFormatConverter>&,
			Microsoft::WRL::ComPtr<IWICBitmapFrameDecode>&);
		static bool CopyDecodedPixels(Microsoft::WRL::ComPtr<IWICFormatConverter>&, UINT, UINT,
			std::vector<std::uint8_t>&);
		static Result EncodeWithWic(std::span<const std::uint8_t>, std::uint32_t, std::uint32_t,
			std::vector<std::uint8_t>&);
		static bool WriteRgbaFrame(Microsoft::WRL::ComPtr<IWICBitmapFrameEncode>&,
			Microsoft::WRL::ComPtr<IWICBitmapEncoder>&, std::span<const std::uint8_t>, std::uint32_t, std::uint32_t);
		static bool ExtractPngStream(Microsoft::WRL::ComPtr<IStream>&, std::vector<std::uint8_t>&);
	};
}

namespace MiniMapLib::Utilities::Image
{
	/** Converts the internal Windows result into the platform-neutral public value. */
	PngCodec::Result PngCodec::Decode(std::span<const std::uint8_t> png,
		std::uint32_t expectedWidth, std::uint32_t expectedHeight, std::vector<std::uint8_t>& rgba)
	{
		const auto result = Private::PngCodecImplementation::Decode(png, expectedWidth, expectedHeight, rgba);
		return {result.Status, static_cast<std::int32_t>(result.Error)};
	}

	/** Converts the internal Windows result into the platform-neutral public value. */
	PngCodec::Result PngCodec::Encode(std::span<const std::uint8_t> rgba,
		std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t>& png)
	{
		const auto result = Private::PngCodecImplementation::Encode(rgba, width, height, png);
		return {result.Status, static_cast<std::int32_t>(result.Error)};
	}
}

namespace MiniMapLib::Utilities::Image::Private
{
	/** Decodes one PNG to RGBA8 and leaves the output unchanged on failure. */
	PngCodecImplementation::Result PngCodecImplementation::Decode(
		std::span<const std::uint8_t> png, std::uint32_t expectedWidth, std::uint32_t expectedHeight,
		std::vector<std::uint8_t>& rgba)
	{
		if (!expectedWidth || !expectedHeight || expectedWidth > 4096 || expectedHeight > 4096 ||
			png.empty() || png.size() > 128u * 1024u * 1024u || png.size() > (std::numeric_limits<DWORD>::max)())
		{
			return {ResultStatus::Invalid, E_INVALIDARG};
		}
		PngCodecApartment apartment;
		if (!apartment.IsAvailable()) return {ResultStatus::Unavailable, apartment.InitializationError()};
		return DecodeWithWic(png, expectedWidth, expectedHeight, rgba);
	}

	/** Encodes RGBA8 pixels to PNG without copying or mutating the source allocation. */
	PngCodecImplementation::Result PngCodecImplementation::Encode(
		std::span<const std::uint8_t> rgba, std::uint32_t width, std::uint32_t height,
		std::vector<std::uint8_t>& png)
	{
		if (!width || !height || width > 4096 || height > 4096 ||
			std::uint64_t(width) * height * 4 > 64u * 1024u * 1024u ||
			rgba.size() != std::size_t(width) * height * 4)
		{
			return {ResultStatus::Invalid, E_INVALIDARG};
		}
		PngCodecApartment apartment;
		if (!apartment.IsAvailable()) return {ResultStatus::Unavailable, apartment.InitializationError()};
		return EncodeWithWic(rgba, width, height, png);
	}

	/** Creates WIC decoder objects and validates the input frame and output size. */
	PngCodecImplementation::Result PngCodecImplementation::DecodeWithWic(
		std::span<const std::uint8_t> png, std::uint32_t expectedWidth, std::uint32_t expectedHeight,
		std::vector<std::uint8_t>& rgba)
	{
		using Microsoft::WRL::ComPtr;
		ComPtr<IWICImagingFactory> factory;
		ComPtr<IWICStream> stream;
		ComPtr<IWICBitmapDecoder> decoder;
		ComPtr<IWICBitmapFrameDecode> frame;
		ComPtr<IWICFormatConverter> converter;
		HRESULT result = CreateFactory(factory);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = factory->CreateStream(&stream);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = stream->InitializeFromMemory(const_cast<BYTE*>(png.data()), DWORD(png.size()));
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
		if (FAILED(result)) return {ResultStatus::Invalid, result};
		result = decoder->GetFrame(0, &frame);
		if (FAILED(result)) return {ResultStatus::Invalid, result};
		UINT width = 0;
		UINT height = 0;
		result = frame->GetSize(&width, &height);
		if (FAILED(result) || width != expectedWidth || height != expectedHeight)
			return {ResultStatus::Invalid, result};
		result = factory->CreateFormatConverter(&converter);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = InitializeRgbaConverter(converter, frame);
		if (FAILED(result)) return {ResultStatus::Invalid, result};
		return CopyDecodedPixels(converter, width, height, rgba)
			? Result{ResultStatus::Complete, S_OK} : Result{ResultStatus::Invalid, E_FAIL};
	}

	/** Creates the WIC factory required by both codec operations. */
	HRESULT PngCodecImplementation::CreateFactory(Microsoft::WRL::ComPtr<IWICImagingFactory>& factory)
	{
		return CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
	}

	/** Configures WIC conversion to the exact straight 32-bit RGBA format. */
	HRESULT PngCodecImplementation::InitializeRgbaConverter(
		Microsoft::WRL::ComPtr<IWICFormatConverter>& converter,
		Microsoft::WRL::ComPtr<IWICBitmapFrameDecode>& frame)
	{
		return converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
			WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
	}

	/** Publishes decoded pixels only after checked dimensions bound the destination allocation. */
	bool PngCodecImplementation::CopyDecodedPixels(
		Microsoft::WRL::ComPtr<IWICFormatConverter>& converter, UINT width, UINT height,
		std::vector<std::uint8_t>& rgba)
	{
		const std::size_t bytes = std::size_t(width) * height * 4;
		if (bytes > 64u * 1024u * 1024u || bytes > (std::numeric_limits<UINT>::max)())
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"PNG decode failed, operation = ValidateDecodedPixelBuffer, width = %u, height = %u, byteCount = %llu",
				width, height, static_cast<unsigned long long>(bytes));
			return false;
		}
		std::vector<std::uint8_t> decoded(bytes);
		const HRESULT copyResult = converter->CopyPixels(nullptr, width * 4, UINT(bytes), decoded.data());
		if (FAILED(copyResult))
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"PNG decode failed, operation = IWICFormatConverter::CopyPixels, nativeResult = 0x%08lX, width = %u, height = %u",
				static_cast<unsigned long>(copyResult), width, height);
			return false;
		}
		rgba.swap(decoded);
		return true;
	}

	/** Encodes the bounded image into an owned HGLOBAL stream and extracts PNG bytes. */
	PngCodecImplementation::Result PngCodecImplementation::EncodeWithWic(
		std::span<const std::uint8_t> rgba, std::uint32_t width, std::uint32_t height,
		std::vector<std::uint8_t>& png)
	{
		using Microsoft::WRL::ComPtr;
		ComPtr<IWICImagingFactory> factory;
		ComPtr<IStream> stream;
		ComPtr<IWICBitmapEncoder> encoder;
		ComPtr<IWICBitmapFrameEncode> frame;
		HRESULT result = CreateFactory(factory);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = CreateStreamOnHGlobal(nullptr, TRUE, &stream);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = encoder->CreateNewFrame(&frame, nullptr);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = frame->Initialize(nullptr);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		result = frame->SetSize(width, height);
		if (FAILED(result)) return {ResultStatus::Unavailable, result};
		if (!WriteRgbaFrame(frame, encoder, rgba, width, height)) return {ResultStatus::Unavailable, E_FAIL};
		return ExtractPngStream(stream, png)
			? Result{ResultStatus::Complete, S_OK} : Result{ResultStatus::Unavailable, E_FAIL};
	}

	/** Converts bounded encoder input to BGRA as required by the legacy WIC path. */
	bool PngCodecImplementation::WriteRgbaFrame(
		Microsoft::WRL::ComPtr<IWICBitmapFrameEncode>& frame,
		Microsoft::WRL::ComPtr<IWICBitmapEncoder>& encoder, std::span<const std::uint8_t> rgba,
		std::uint32_t width, std::uint32_t height)
	{
		std::vector<std::uint8_t> bgra(rgba.begin(), rgba.end());
		for (std::size_t offset = 0; offset < bgra.size(); offset += 4)
			std::swap(bgra[offset], bgra[offset + 2]);
		WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
		return SUCCEEDED(frame->SetPixelFormat(&pixelFormat)) &&
			IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGRA) &&
			SUCCEEDED(frame->WritePixels(height, width * 4, UINT(bgra.size()), bgra.data())) &&
			SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
	}

	/** Rewinds the committed PNG stream and publishes bytes after strict size checks. */
	bool PngCodecImplementation::ExtractPngStream(
		Microsoft::WRL::ComPtr<IStream>& stream, std::vector<std::uint8_t>& png)
	{
		STATSTG info{};
		LARGE_INTEGER start{};
		const HRESULT statResult = stream->Stat(&info, STATFLAG_NONAME);
		if (FAILED(statResult))
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"PNG stream extraction failed, operation = IStream::Stat, nativeResult = 0x%08lX",
				static_cast<unsigned long>(statResult));
			return false;
		}
		if (!info.cbSize.QuadPart || info.cbSize.QuadPart > 128u * 1024u * 1024u)
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"PNG stream extraction failed, operation = ValidateEncodedSize, byteCount = %llu",
				static_cast<unsigned long long>(info.cbSize.QuadPart));
			return false;
		}
		const HRESULT seekResult = stream->Seek(start, STREAM_SEEK_SET, nullptr);
		if (FAILED(seekResult))
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"PNG stream extraction failed, operation = IStream::Seek, nativeResult = 0x%08lX",
				static_cast<unsigned long>(seekResult));
			return false;
		}
		std::vector<std::uint8_t> encoded(std::size_t(info.cbSize.QuadPart));
		ULONG read = 0;
		const HRESULT readResult = stream->Read(encoded.data(), ULONG(encoded.size()), &read);
		if (FAILED(readResult) || read != encoded.size())
		{
			MiniMapLib::Services::Logf(MiniMapLib::Services::Level::Error,
				"PNG stream extraction failed, operation = IStream::Read, nativeResult = 0x%08lX, expectedBytes = %llu, actualBytes = %lu",
				static_cast<unsigned long>(readResult),
				static_cast<unsigned long long>(encoded.size()), static_cast<unsigned long>(read));
			return false;
		}
		png.swap(encoded);
		return true;
	}
}

#endif // MINIMAP_BUILDING_PIPELINE
