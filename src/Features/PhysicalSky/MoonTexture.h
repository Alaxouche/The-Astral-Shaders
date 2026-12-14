#pragma once

namespace MoonTexture
{
	/** @brief Outcome of a moon texture measurement. */
	struct MeanColor
	{
		bool pending = false;         // still being measured on a worker thread; ask again next frame
		std::optional<float3> mean;  // linear sRGB mean, or nullopt when the texture cannot be read
	};

	/**
	 * @brief Mean linear colour times alpha over a moon texture, decoded as Sky.hlsl's TextureToWorking does.
	 *
	 * The first request for a path starts the measurement on a worker thread and reports it pending: moon
	 * textures are often 4K BC7, and decoding one on the render thread stalled the frame for over a second.
	 * @param path Texture path as the engine stores it, e.g. "Data/Textures/Sky/Masser_full.dds"; loose or archived.
	 * @param linearLighting Whether Linear Lighting's legacy texture gamma decode applies.
	 * @return The measurement, cached per path and mode once finished.
	 */
	MeanColor GetMeanColor(std::string_view path, bool linearLighting);
}
