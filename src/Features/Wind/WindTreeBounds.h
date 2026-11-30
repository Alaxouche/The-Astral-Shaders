#pragma once

/**
 * @brief Tree bounds for Wind's trunk bend, computed once when a tree model loads.
 *
 * For models under meshes/trees, every geometry below a BSLeafAnimNode gets an "OS_TreeWindBounds"
 * NiFloatsExtraData (the name Open Shaders uses) carrying the tree's height and a trunk axis from its
 * base to its crown, in that geometry's model space. A tree without it does not bend.
 */
namespace WindTreeBounds
{
	struct Bounds
	{
		float3 probeBase{};
		float3 probeTop{};
		float height{};
	};

	/** @brief Hooks model creation to attach bounds to tree models. Call once, from PostPostLoad. */
	void Install();

	/** @brief Reads a geometry's tree bounds; false when it has none or they are invalid. */
	[[nodiscard]] bool Read(const RE::BSGeometry& a_geometry, Bounds& o_bounds);
}
