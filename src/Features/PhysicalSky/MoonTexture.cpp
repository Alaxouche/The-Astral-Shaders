#include "MoonTexture.h"

#include <DirectXTex.h>
#include <future>

namespace
{
	/** @brief Matches ColorManagement::LEGACY_TEXTURE_GAMMA, the decode TextureToWorking applies under Linear Lighting. */
	constexpr float kLegacyTextureGamma = 1.8f;
	constexpr std::string_view kDataPrefix = "data\\";
	constexpr auto kDecodeFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;

	/** @brief Lowercase, backslashed path relative to Data, as BSResourceNiBinaryStream expects. */
	std::string ResourcePath(std::string_view path)
	{
		std::string result(path);
		std::ranges::transform(result, result.begin(), [](unsigned char c) { return c == '/' ? '\\' : static_cast<char>(std::tolower(c)); });
		if (result.starts_with(kDataPrefix))
			result.erase(0, kDataPrefix.size());
		return result;
	}

	/** @brief Largest mip edge measured. A box-filtered mip keeps the texture's mean; decoding 4K costs 16x more for the same answer. */
	constexpr size_t kMeasureEdge = 1024;

	/** @brief Decodes the first mip no larger than kMeasureEdge and averages its colour weighted by alpha, as the disc is alpha blended. */
	std::optional<float3> Measure(const std::string& resourcePath, bool linearLighting)
	{
		RE::BSResourceNiBinaryStream stream(resourcePath);
		if (!stream.good())
			return std::nullopt;
		std::vector<uint8_t> bytes(stream.stream->totalSize);
		if (!stream.read(bytes.data(), static_cast<uint32_t>(bytes.size())))
			return std::nullopt;

		DirectX::ScratchImage source, decoded;
		if (FAILED(DirectX::LoadFromDDSMemory(bytes.data(), bytes.size(), DirectX::DDS_FLAGS_NONE, nullptr, source)))
			return std::nullopt;
		size_t mip = 0;
		while (mip + 1 < source.GetMetadata().mipLevels) {
			const auto* image = source.GetImage(mip, 0, 0);
			if (!image || std::max(image->width, image->height) <= kMeasureEdge)
				break;
			++mip;
		}
		const auto* measured = source.GetImage(mip, 0, 0);
		if (!measured)
			return std::nullopt;
		const auto& top = *measured;
		const HRESULT decodeResult = DirectX::IsCompressed(top.format) ? DirectX::Decompress(top, kDecodeFormat, decoded) :
		                                                                 DirectX::Convert(top, kDecodeFormat, DirectX::TEX_FILTER_DEFAULT, 0.f, decoded);
		if (FAILED(decodeResult))
			return std::nullopt;

		const auto& image = *decoded.GetImage(0, 0, 0);
		std::array<double, 3> sum{};
		for (size_t y = 0; y < image.height; ++y) {
			const auto* row = reinterpret_cast<const float*>(image.pixels + y * image.rowPitch);
			for (size_t x = 0; x < image.width; ++x) {
				const float* texel = row + x * 4;
				for (size_t channel = 0; channel < sum.size(); ++channel) {
					const float value = std::max(texel[channel], 0.f);
					sum[channel] += (linearLighting ? std::pow(value, kLegacyTextureGamma) : value) * texel[3];
				}
			}
		}
		const double texelCount = static_cast<double>(image.width * image.height);
		return float3(static_cast<float>(sum[0] / texelCount), static_cast<float>(sum[1] / texelCount), static_cast<float>(sum[2] / texelCount));
	}
}

MoonTexture::MeanColor MoonTexture::GetMeanColor(std::string_view path, bool linearLighting)
{
	if (path.empty())
		return {};

	// Only the render thread calls this, so the maps need no lock; the workers only see their own copies.
	static std::array<std::unordered_map<std::string, std::shared_future<std::optional<float3>>>, 2> caches;
	auto& cache = caches[linearLighting];
	auto resourcePath = ResourcePath(path);
	auto found = cache.find(resourcePath);
	if (found == cache.end()) {
		auto task = std::async(std::launch::async, [resourcePath, linearLighting]() -> std::optional<float3> {
			try {
				const auto mean = Measure(resourcePath, linearLighting);
				if (!mean)
					logger::warn("[Physical Sky] Cannot read moon texture '{}'; its disc falls back to vanilla brightness", resourcePath);
				return mean;
			} catch (...) {
				logger::warn("[Physical Sky] Moon texture '{}' failed to decode; its disc falls back to vanilla brightness", resourcePath);
				return std::nullopt;
			}
		});
		found = cache.emplace(std::move(resourcePath), task.share()).first;
	}
	if (found->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return { .pending = true };
	return { .mean = found->second.get() };
}
