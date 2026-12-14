#pragma once

#include <optional>

/**
 * Quality profiles: Performance, Standard and Ultra as one-click sets of the settings that trade frame time for
 * quality. Standard is the defaults. A profile writes only its own settings, so every other edit stays.
 *
 * The game is usually CPU bound (draw submission on the render thread), so the tiers move CPU work (sky
 * occlusion redraws, local shadow redraws, particle and grass reach) and GPU work (upscaler ratio, GI, clouds)
 * together, with Standard spending the GPU headroom a CPU-bound frame leaves.
 */
namespace QualityProfiles
{
	enum class Tier
	{
		Performance,
		Standard,
		Ultra,
		Count
	};

	/** @brief Writes the tier's values into every loaded feature it covers, as an edit the user can save or revert. */
	void Apply(Tier a_tier);

	/** @brief The tier whose values every covered loaded feature currently holds, or nullopt when they mix. */
	std::optional<Tier> Detect();

	/** @brief The Quality Profile card: the current tier and one button per tier. */
	void DrawCard();

	/** @brief Table of every setting a tier writes: its value per tier and the current value, mismatches highlighted. */
	void DrawTable();

	/**
	 * Performance governor: holds a target frame time by moving the profile settings between the tiers in half
	 * steps, CPU-side and GPU-side settings separately. Present's wait share says which side holds the frame: a
	 * CPU-bound frame lowers the CPU settings and frees nothing by lowering the GPU ones, and the reverse. It never
	 * touches settings that reallocate targets or change the render resolution, and it puts every value back when
	 * turned off.
	 */
	namespace Governor
	{
		/** @brief Per-frame step on the render thread, after the profiler closed the frame. Cheap unless it moves a level. */
		void Tick();

		/** @brief The governor card: toggle, target, ceiling and what it is doing. */
		void DrawCard();

		/** @brief Reads the saved governor settings; feature settings were just reloaded, so any running state is dropped. */
		void Load(const nlohmann::json& a_json);

		/** @brief Writes the governor settings. */
		void Save(nlohmann::json& o_json);

		/** @brief A profile was applied by hand: the governor takes those values as its new baseline. */
		void OnProfileApplied();
	}
}
