#pragma once

namespace RE
{
	class BSRenderPass;
}

/**
 * @brief Point-light shadow mesh exclusions, ported from open-shaders' Shadow Limit Fix.
 *
 * JSON files in Data\SKSE\Plugins\CommunityShaders\LightLimitFix\ShadowMeshExclusions list NIF paths
 * (relative to the meshes folder) whose geometry stops casting point and spot light shadows. The sun
 * keeps its shadows: only paraboloid and cube shadow-map passes are filtered.
 */
namespace ShadowMeshExclusions
{
	/** @brief Loads the union of the mesh lists in the exclusion directory. */
	void Reload();
	/** @brief Shows the file editor and the world mesh picker. */
	void DrawSettings();
	/** @brief Tests the current point-light shadow draw against the loaded NIFs. */
	bool ShouldSkip(const RE::BSRenderPass* a_pass);
	/** @brief Consumes an edit that requires cached point-light shadows to be redrawn. */
	bool ConsumeShadowRefresh();
	/** @brief True while at least one excluded mesh resolved to drawable geometry. */
	bool IsActive();
}
