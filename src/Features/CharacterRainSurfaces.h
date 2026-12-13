#pragma once

#include <cstdint>

namespace CharacterRainSurfaces
{
	/** @brief Installs the main-update hook that tags queued actor geometry. */
	void Install();
	/** @brief Registers actor-load and equipment-change event listeners. */
	void RegisterEvents();
	/** @brief Queues actors already present after a save finishes loading. */
	void QueueLoadedActors();
	/**
	 * @brief Sets the character and held-weapon descriptor bits for one Lighting draw.
	 * @details Called from State::UpdateLightingShaderPermutation before the engine's SetupGeometry. The bits alias
	 *          the Sky-only IsSecunda and IsStarField bits, so this clears them on every Lighting draw.
	 */
	void UpdatePermutation(RE::BSRenderPass* a_pass, std::uint32_t& a_descriptor);
}
