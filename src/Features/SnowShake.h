#pragma once

#include "Feature.h"

struct SnowCover;

// C4324: the 16-byte-aligned GPUData member requires padding in SnowShake.
#pragma warning(push)
#pragma warning(disable: 4324)

// Snow shaken off trees and bushes, owned and driven by Snow Cover.
//
// Actors pushing through bushes and small trees, projectiles striking a tree, explosions and shouts knock loose
// the snow Snow Cover lays on tree foliage. Each knock opens a patch: an ellipsoid (horizontal radius, vertical
// half-height) in which the foliage snow is cleared by a 0-1 amount. The patches nearest the camera go to the
// shaders (Snow Cover's ApplySnowBase, TREE_ANIM geometry only, so the ground under a tree keeps its snow), and
// every knock that frees real snow asks Particle Simulation for a falling clump and powder burst. Patches close
// again while it snows, faster in heavy snow, and very slowly when it does not.
//
// Threading: detection walks loaded references and actors, so it runs inside the engine's main update. The patch
// list is published under a lock; the render thread copies the GPU snapshot into Snow Cover's per-frame buffer.
// Impact and blast hooks fire on game threads and only queue events.
struct SnowShake
{
public:
	static constexpr uint32_t MAX_PATCHES = 16;

	struct Settings
	{
		bool Enabled = true;
		bool Actors = true;
		bool Impacts = true;
		float Strength = 1.0f;
		float RegrowMinutes = 6.0f;
		bool Roofs = true;  ///< Snow slides off roof edges after a snowfall and on sunny days
	};

	struct alignas(16) GPUData
	{
		uint32_t Count = 0;
		float Strength = 0.0f;
		uint32_t pad[2]{};
		float4 Spheres[MAX_PATCHES]{};  // xyz absolute world centre, w horizontal radius
		float4 Shapes[MAX_PATCHES]{};   // x vertical half-height, y cleared amount 0-1
	};
	static_assert(sizeof(GPUData) == 16 + 32 * MAX_PATCHES);

	Settings settings;

	/** @brief Installs the main-update, impact and explosion hooks. Called from SnowCover::PostPostLoad. */
	void PostPostLoad();
	/** @brief Registers the spell cast sink that turns shouts into blasts. Called from SnowCover::DataLoaded. */
	void DataLoaded();

	/** @brief Detects contacts, ages patches and publishes the GPU snapshot. Main thread only.
	 *  @param a_owner Snow Cover, for its snow amount queries.
	 *  @param a_covering Whether Snow Cover is drawing snow in this worldspace (false clears every patch).
	 *  @param a_snowing Snowfall density 0-1 (0 when it is not snowing). */
	void UpdateMain(const SnowCover& a_owner, bool a_covering, float a_snowing);

	/** @brief Copies the latest GPU snapshot. Render thread. */
	void CopyGPUData(GPUData& o_data);

	/** @brief Queues a projectile striking a reference; trees among them get a local patch. Any thread. */
	void QueueImpact(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_position);
	/** @brief Queues a blast (explosion or shout) that shakes every tree in reach. Any thread.
	 *  @param a_position Blast centre in world space.
	 *  @param a_radius Horizontal reach in world units. */
	void QueueBlast(const RE::NiPoint3& a_position, float a_radius);

	void DrawSettings();
	void LoadSettings(const json& a_json);
	void SaveSettings(json& o_json) const;
	void RestoreDefaultSettings() { settings = {}; }

private:
	struct Patch
	{
		RE::FormID tree = 0;
		RE::NiPoint3 center;
		float radius = 0.0f;
		float height = 0.0f;
		float amount = 0.0f;
	};

	struct Tree
	{
		RE::FormID id = 0;
		RE::NiPoint3 base;
		RE::NiPoint3 crown;
		float halfWidth = 0.0f;
		float height = 0.0f;
		float cooldown = 0.0f;
	};

	/** A building's roof outline at its eaves: the bound's footprint corners, lifted to eave height. */
	struct Roof
	{
		std::array<RE::NiPoint3, 4> eaves;
		RE::NiPoint3 center;
		float groundZ = 0.0f;
	};

	struct Blast
	{
		RE::NiPoint3 position;
		float radius = 0.0f;
		RE::FormID tree = 0;
	};

	void ScanTrees(const RE::NiPoint3& a_center);
	void DetectActors(const SnowCover& a_owner, float a_deltaTime);
	void ApplyBlasts(const SnowCover& a_owner);
	void Shake(const SnowCover& a_owner, Tree& a_tree, const RE::NiPoint3& a_center, float a_radius, float a_height, float a_amount);
	float ClearedAt(const RE::NiPoint3& a_position) const;
	void Publish(const RE::NiPoint3& a_eye);
	void AddRoof(const RE::TESObjectREFR* a_ref);
	bool IsBuildingCached(const RE::TESObjectREFR* a_ref);
	void SlideRoofs(const SnowCover& a_owner, float a_deltaTime, float a_snowing, const RE::NiPoint3& a_eye);

	std::vector<Tree> trees;
	std::vector<Patch> patches;
	std::vector<Roof> roofs;
	std::unordered_map<RE::FormID, bool> buildingBases;
	float roofTimer = 0.0f;
	float afterSnowfall = 0.0f;
	float lastSnowing = 0.0f;
	std::minstd_rand roofRandom{ 0x5EED };
	std::atomic<uint32_t> roofCount = 0;
	std::atomic<uint32_t> roofSlides = 0;
	float scanTimer = 0.0f;
	RE::NiPoint3 scanCenter;
	bool scanned = false;

	std::mutex queueLock;
	std::vector<Blast> queuedBlasts;
	std::vector<Blast> drainedBlasts;

	std::mutex publishLock;
	GPUData published{};

	std::atomic<bool> listening = false;
	std::atomic<uint32_t> treeCount = 0;
	std::atomic<uint32_t> shakesThisSession = 0;
};

#pragma warning(pop)
