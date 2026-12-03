#pragma once

/**
 * @brief The Performance page: frame summary with the frame budget bar, the per-feature cost table and the overlay settings in one place,
 * modelled on Open Shaders' Performance page. The deep tools (captures, exports) stay under Advanced > Profiling.
 */
class PerformanceRenderer
{
public:
	/** @brief Renders the Performance page into the menu's right panel. */
	static void Render();
};
