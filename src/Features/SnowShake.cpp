#include "SnowShake.h"

#include "Features/ParticleSim.h"
#include "Features/SnowDeformation.h"
#include "Features/SnowCover.h"
#include "Globals.h"
#include "I18n/I18n.h"
#include "State.h"
#include "Utils/Game.h"
#include "Utils/UI.h"

namespace
{
	// Trees are cached in this reach of the player, rescanned when the player has moved a quarter of it or every few seconds.
	constexpr float kScanRadius = 3000.0f;
	constexpr float kScanInterval = 3.0f;
	// Patches beyond this distance are forgotten: their snow is back by the time the player returns.
	constexpr float kForgetDistance = 6000.0f;
	constexpr size_t kMaxTrackedPatches = SnowShake::MAX_PATCHES * 4;
	constexpr size_t kMaxTreesPerBlast = 12;
	constexpr float kMaxDeltaTime = 0.1f;
	// Actors slower than this (units per second) lean on a bush without shaking it.
	constexpr float kMinShakeSpeed = 40.0f;
	// A tree is reachable by an actor while its height is under this many actor heights.
	constexpr float kReachHeights = 3.0f;
	// Trees shorter than this many actor heights are bushes: one brush clears the whole plant.
	constexpr float kBushHeights = 1.6f;
	constexpr float kTreeCooldown = 1.2f;
	// Below this Snow Cover amount there is no foliage snow worth shaking.
	constexpr float kMinSnow = 0.05f;
	// Patches close this many times slower while it is not snowing.
	constexpr float kDryRegrowFactor = 8.0f;
	// Roofs: buildings within this reach of the player shed snow, from eaves this share of the bound's height up.
	constexpr float kRoofReach = 1800.0f;
	constexpr float kEaveHeight = 0.55f;
	constexpr float kMinRoofSide = 250.0f;
	constexpr float kMinRoofHeight = 200.0f;
	constexpr float kMaxRoofHeight = 3000.0f;
	// Slides per second: in the minutes after a snowfall ends, on a clear day's midday thaw, and now and then while it snows.
	constexpr float kAfterSnowfallSeconds = 600.0f;
	constexpr float kAfterSnowfallRate = 1.0f / 6.0f;
	constexpr float kThawRate = 1.0f / 25.0f;
	constexpr float kSnowingRate = 1.0f / 45.0f;

	bool IsBuilding(const RE::TESObjectREFR* a_ref)
	{
		const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		if (!base || base->GetFormType() != RE::FormType::Static)
			return false;
		const auto* model = base->As<RE::TESModel>();
		const char* path = model ? model->GetModel() : nullptr;
		if (!path || !*path)
			return false;
		std::string lower(path);
		std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return lower.find("architecture") != std::string::npos;
	}

	/** Cleared share inside a patch: the shader's ellipsoid falloff (SnowCover::GetShakeClear). */
	float Falloff(const RE::NiPoint3& a_delta, float a_radius, float a_height)
	{
		const float x = (a_delta.x * a_delta.x + a_delta.y * a_delta.y) / std::max(a_radius * a_radius, 1.0f);
		const float z = (a_delta.z * a_delta.z) / std::max(a_height * a_height, 1.0f);
		const float q = std::clamp((x + z - 0.45f) / 0.55f, 0.0f, 1.0f);
		return 1.0f - q * q * (3.0f - 2.0f * q);
	}

	bool IsTree(const RE::TESObjectREFR* a_ref)
	{
		const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		return base && base->GetFormType() == RE::FormType::Tree;
	}

	// The engine's main update, so the tree cache and actor walk never run at Present (see Util::MainUpdateCallSite).
	struct MainUpdate_SnowShake
	{
		static void thunk()
		{
			func();
			auto& snowCover = globals::features::snowCover;
			if (snowCover.loaded)
				snowCover.UpdateShake();
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// Same slot and signature as Snow Deformation's impact hook; both chain to the previous entry.
	template <class T>
	struct Projectile_AddImpact
	{
		static RE::Projectile::ImpactData* thunk(RE::Projectile* a_projectile, RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_position, const RE::NiPoint3& a_velocity, RE::hkpCollidable* a_collidable, int32_t a_arg6, uint32_t a_arg7)
		{
			if (a_ref && IsTree(a_ref))
				globals::features::snowCover.shake.QueueImpact(a_ref, a_position);
			return func(a_projectile, a_ref, a_position, a_velocity, a_collidable, a_arg6, a_arg7);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct Explosion_Initialize
	{
		static void thunk(RE::Explosion* a_explosion)
		{
			func(a_explosion);
			if (!a_explosion)
				return;
			const auto* object = a_explosion->GetBaseObject();
			const auto* base = object ? object->As<RE::BGSExplosion>() : nullptr;
			if (!base)
				return;
			const auto& data = a_explosion->GetExplosionRuntimeData();
			const float radius = data.radius > 0.0f ? data.radius : base->data.radius;
			globals::features::snowCover.shake.QueueBlast(a_explosion->GetPosition(), std::clamp(radius * 1.5f, 150.0f, 1500.0f));
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// Shouts throw a wave ahead of the caster: the blast sits a few metres in front, as wide as it is far.
	struct SpellCastSink : RE::BSTEventSink<RE::TESSpellCastEvent>
	{
		RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* a_event, RE::BSTEventSource<RE::TESSpellCastEvent>*) override
		{
			if (!a_event || !a_event->object)
				return RE::BSEventNotifyControl::kContinue;
			auto* spell = RE::TESForm::LookupByID<RE::SpellItem>(a_event->spell);
			if (!spell || spell->GetSpellType() != RE::MagicSystem::SpellType::kVoicePower)
				return RE::BSEventNotifyControl::kContinue;
			auto* caster = a_event->object.get();
			constexpr float kReach = 500.0f;
			const float yaw = caster->GetAngleZ();
			const auto position = caster->GetPosition() + RE::NiPoint3(std::sin(yaw) * kReach, std::cos(yaw) * kReach, 0.0f);
			globals::features::snowCover.shake.QueueBlast(position, kReach);
			return RE::BSEventNotifyControl::kContinue;
		}
	};
	SpellCastSink spellCastSink;
}

#define I18N_KEY_PREFIX "feature.snow_cover."

void SnowShake::PostPostLoad()
{
	if (REL::Module::IsVR()) {
		logger::info("[SnowCover] Snow shake is not available in VR");
		return;
	}
	stl::write_vfunc<0xBD, Projectile_AddImpact<RE::ArrowProjectile>>(RE::VTABLE_ArrowProjectile[0]);
	stl::write_vfunc<0xBD, Projectile_AddImpact<RE::MissileProjectile>>(RE::VTABLE_MissileProjectile[0]);
	stl::write_vfunc<0xA2, Explosion_Initialize>(RE::VTABLE_Explosion[0]);
	constexpr std::size_t kThunkBytes = 14;
	if (SKSE::GetTrampoline().free_size() >= kThunkBytes) {
		stl::write_thunk_call<MainUpdate_SnowShake>(Util::MainUpdateCallSite());
		logger::info("[SnowCover] Installed snow shake hooks");
	} else {
		logger::warn("[SnowCover] Trampoline has {} bytes free; snow shake contact detection is off", SKSE::GetTrampoline().free_size());
	}
}

void SnowShake::DataLoaded()
{
	if (REL::Module::IsVR())
		return;
	if (auto* source = RE::ScriptEventSourceHolder::GetSingleton())
		source->AddEventSink<RE::TESSpellCastEvent>(&spellCastSink);
}

void SnowShake::QueueImpact(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_position)
{
	if (!listening.load(std::memory_order_relaxed) || !settings.Impacts || !a_ref)
		return;
	std::scoped_lock lock(queueLock);
	if (queuedBlasts.size() < 64)
		queuedBlasts.push_back({ a_position, 0.0f, a_ref->GetFormID() });
}

void SnowShake::QueueBlast(const RE::NiPoint3& a_position, float a_radius)
{
	if (!listening.load(std::memory_order_relaxed) || !settings.Impacts || !std::isfinite(a_position.x) || !std::isfinite(a_position.y) || !std::isfinite(a_position.z))
		return;
	std::scoped_lock lock(queueLock);
	if (queuedBlasts.size() < 64)
		queuedBlasts.push_back({ a_position, a_radius, 0 });
}

void SnowShake::UpdateMain(const SnowCover& a_owner, bool a_covering, float a_snowing)
{
	auto* player = globals::game::player;
	const bool on = settings.Enabled && a_covering && player && player->Is3DLoaded() && !Util::IsInterior();
	listening.store(on, std::memory_order_relaxed);
	if (!on) {
		if (!patches.empty() || !trees.empty() || !roofs.empty()) {
			patches.clear();
			trees.clear();
			roofs.clear();
			roofCount.store(0, std::memory_order_relaxed);
			treeCount.store(0, std::memory_order_relaxed);
			scanned = false;
			Publish({});
		}
		std::scoped_lock lock(queueLock);
		queuedBlasts.clear();
		return;
	}

	const float frameTime = RE::GetSecondsSinceLastFrame();
	const float dt = std::isfinite(frameTime) ? std::clamp(frameTime, 0.0f, kMaxDeltaTime) : 0.0f;
	const auto eye = player->GetPosition();

	scanTimer += dt;
	if (!scanned || scanTimer >= kScanInterval || scanCenter.GetDistance(eye) > kScanRadius * 0.25f)
		ScanTrees(eye);

	for (auto& tree : trees)
		tree.cooldown = std::max(tree.cooldown - dt, 0.0f);

	if (settings.Actors)
		DetectActors(a_owner, dt);
	ApplyBlasts(a_owner);
	SlideRoofs(a_owner, dt, a_snowing, eye);

	// Snowfall closes the holes; without it they close far more slowly so a cleared wood does not stay bare for good.
	const float regrowSeconds = std::max(settings.RegrowMinutes, 0.1f) * 60.0f * (a_snowing > 0.0f ? 1.0f / std::max(a_snowing, 0.25f) : kDryRegrowFactor);
	const float regrow = dt / regrowSeconds;
	std::erase_if(patches, [&](Patch& a_patch) {
		a_patch.amount -= regrow;
		return a_patch.amount <= 0.0f || a_patch.center.GetDistance(eye) > kForgetDistance;
	});
	if (patches.size() > kMaxTrackedPatches) {
		std::ranges::sort(patches, [&](const Patch& a_lhs, const Patch& a_rhs) { return a_lhs.center.GetSquaredDistance(eye) < a_rhs.center.GetSquaredDistance(eye); });
		patches.resize(kMaxTrackedPatches);
	}
	Publish(eye);
}

void SnowShake::ScanTrees(const RE::NiPoint3& a_center)
{
	scanTimer = 0.0f;
	scanCenter = a_center;
	scanned = true;

	std::unordered_map<RE::FormID, float> cooldowns;
	for (const auto& tree : trees) {
		if (tree.cooldown > 0.0f)
			cooldowns.emplace(tree.id, tree.cooldown);
	}
	trees.clear();
	roofs.clear();

	auto* tes = RE::TES::GetSingleton();
	auto* player = globals::game::player;
	if (!tes || !player)
		return;
	tes->ForEachReferenceInRange(player, kScanRadius, [&](RE::TESObjectREFR* a_ref) {
		if (!a_ref || a_ref->IsDisabled() || a_ref->IsDeleted())
			return RE::BSContainer::ForEachResult::kContinue;
		if (settings.Roofs && a_ref->GetPosition().GetDistance(a_center) < kRoofReach && IsBuildingCached(a_ref)) {
			AddRoof(a_ref);
			return RE::BSContainer::ForEachResult::kContinue;
		}
		if (!IsTree(a_ref))
			return RE::BSContainer::ForEachResult::kContinue;
		const auto* root = a_ref->Get3D();
		if (!root)
			return RE::BSContainer::ForEachResult::kContinue;
		const auto* base = a_ref->GetBaseObject();
		const auto& bounds = base->boundData;
		const float scale = a_ref->GetScale();
		Tree tree;
		tree.id = a_ref->GetFormID();
		tree.base = a_ref->GetPosition();
		tree.height = static_cast<float>(bounds.boundMax.z - bounds.boundMin.z) * scale;
		tree.halfWidth = 0.5f * static_cast<float>(std::max(bounds.boundMax.x - bounds.boundMin.x, bounds.boundMax.y - bounds.boundMin.y)) * scale;
		tree.crown = root->worldBound.center;
		if (!std::isfinite(tree.height) || !std::isfinite(tree.halfWidth) || tree.height <= 1.0f || tree.halfWidth <= 1.0f || !std::isfinite(tree.crown.z))
			return RE::BSContainer::ForEachResult::kContinue;
		if (const auto found = cooldowns.find(tree.id); found != cooldowns.end())
			tree.cooldown = found->second;
		trees.push_back(tree);
		return RE::BSContainer::ForEachResult::kContinue;
	});
	treeCount.store(static_cast<uint32_t>(trees.size()), std::memory_order_relaxed);
	roofCount.store(static_cast<uint32_t>(roofs.size()), std::memory_order_relaxed);
}

bool SnowShake::IsBuildingCached(const RE::TESObjectREFR* a_ref)
{
	const auto* base = a_ref->GetBaseObject();
	if (!base)
		return false;
	const auto [it, inserted] = buildingBases.try_emplace(base->GetFormID(), false);
	if (inserted)
		it->second = IsBuilding(a_ref);
	return it->second;
}

void SnowShake::AddRoof(const RE::TESObjectREFR* a_ref)
{
	const auto* root = a_ref->Get3D();
	const auto* base = a_ref->GetBaseObject();
	if (!root || !base)
		return;
	const auto& bounds = base->boundData;
	const float sizeX = static_cast<float>(bounds.boundMax.x - bounds.boundMin.x);
	const float sizeY = static_cast<float>(bounds.boundMax.y - bounds.boundMin.y);
	const float sizeZ = static_cast<float>(bounds.boundMax.z - bounds.boundMin.z);
	const float scale = root->world.scale;
	// Walls, fences and props are thin or low; whole castles are hills, not roofs
	if (std::min(sizeX, sizeY) * scale < kMinRoofSide || sizeZ * scale < kMinRoofHeight || sizeZ * scale > kMaxRoofHeight)
		return;
	const float eave = static_cast<float>(bounds.boundMin.z) + sizeZ * kEaveHeight;
	const std::array<RE::NiPoint3, 4> local{
		RE::NiPoint3{ static_cast<float>(bounds.boundMin.x), static_cast<float>(bounds.boundMin.y), eave },
		RE::NiPoint3{ static_cast<float>(bounds.boundMax.x), static_cast<float>(bounds.boundMin.y), eave },
		RE::NiPoint3{ static_cast<float>(bounds.boundMax.x), static_cast<float>(bounds.boundMax.y), eave },
		RE::NiPoint3{ static_cast<float>(bounds.boundMin.x), static_cast<float>(bounds.boundMax.y), eave }
	};
	Roof roof;
	roof.center = RE::NiPoint3{};
	for (size_t i = 0; i < local.size(); ++i) {
		roof.eaves[i] = root->world.translate + root->world.rotate * (local[i] * scale);
		roof.center += roof.eaves[i] * 0.25f;
	}
	roof.groundZ = a_ref->GetPositionZ();
	if (!std::isfinite(roof.center.x) || !std::isfinite(roof.center.y) || !std::isfinite(roof.center.z) || roof.center.z <= roof.groundZ)
		return;
	roofs.push_back(roof);
}

void SnowShake::SlideRoofs(const SnowCover& a_owner, float a_deltaTime, float a_snowing, const RE::NiPoint3& a_eye)
{
	if (a_deltaTime <= 0.0f)
		return;
	if (lastSnowing > 0.0f && a_snowing <= 0.0f)
		afterSnowfall = kAfterSnowfallSeconds;
	lastSnowing = a_snowing;
	afterSnowfall = std::max(afterSnowfall - a_deltaTime, 0.0f);
	if (!settings.Roofs || roofs.empty())
		return;

	float rate = 0.0f;
	if (afterSnowfall > 0.0f)
		rate = kAfterSnowfallRate;
	else if (a_snowing > 0.0f)
		rate = kSnowingRate;
	else if (auto* sky = globals::game::sky; sky && sky->currentWeather && sky->currentWeather->data.flags.any(RE::TESWeather::WeatherDataFlag::kPleasant)) {
		auto* calendar = RE::Calendar::GetSingleton();
		const float hour = calendar ? calendar->GetHour() : 0.0f;
		if (hour > 10.0f && hour < 16.0f)
			rate = kThawRate;
	}
	if (rate <= 0.0f)
		return;

	roofTimer -= a_deltaTime;
	if (roofTimer > 0.0f)
		return;
	std::uniform_real_distribution<float> unit(0.0f, 1.0f);
	roofTimer = (0.5f + unit(roofRandom)) / rate;

	const auto& roof = roofs[std::uniform_int_distribution<size_t>(0, roofs.size() - 1)(roofRandom)];
	if (roof.center.GetDistance(a_eye) > kRoofReach)
		return;
	const size_t edge = std::uniform_int_distribution<size_t>(0, 3)(roofRandom);
	const RE::NiPoint3& from = roof.eaves[edge];
	const RE::NiPoint3& to = roof.eaves[(edge + 1) % 4];
	const float along = 0.15f + 0.7f * unit(roofRandom);
	RE::NiPoint3 point = from + (to - from) * along;
	// Just past the eave, where the slab breaks off and falls clear of the wall
	RE::NiPoint3 outward = point - roof.center;
	outward.z = 0.0f;
	const float length = outward.Length();
	if (length > 1.0f)
		point += outward * (25.0f / length);

	const float snow = a_owner.SnowAmountAt(point);
	auto& particles = globals::features::particleSim;
	if (snow < kMinSnow || !particles.loaded)
		return;
	const float radius = 40.0f + 50.0f * unit(roofRandom);
	particles.QueueSnowDump(point, radius, 30.0f, roof.groundZ, std::min(snow * settings.Strength, 1.0f));
	roofSlides.fetch_add(1, std::memory_order_relaxed);
}

void SnowShake::DetectActors(const SnowCover& a_owner, float a_deltaTime)
{
	if (trees.empty() || a_deltaTime <= 0.0f)
		return;
	auto* player = globals::game::player;
	std::vector<RE::Actor*> actors;
	actors.push_back(player);
	if (auto* lists = RE::ProcessLists::GetSingleton()) {
		for (auto& handle : lists->highActorHandles) {
			auto actor = handle.get();
			if (actor && actor.get() != player && actor->Is3DLoaded() && !actor->IsDead() && actor->GetPosition().GetDistance(scanCenter) < kScanRadius)
				actors.push_back(actor.get());
		}
	}

	for (auto* actor : actors) {
		RE::NiPoint3 velocity;
		actor->GetLinearVelocity(velocity);
		const float speed = std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y);
		if (!std::isfinite(speed) || speed < kMinShakeSpeed)
			continue;
		float height = actor->GetHeight();
		if (!std::isfinite(height) || height <= 1.0f)
			height = 128.0f;
		const float body = std::clamp(height * 0.2f, 16.0f, 200.0f);
		const auto position = actor->GetPosition();
		const float push = std::clamp(speed / 250.0f, 0.5f, 1.2f);
		for (auto& tree : trees) {
			if (tree.cooldown > 0.0f || tree.height > height * kReachHeights)
				continue;
			const float reach = tree.halfWidth * 0.75f + body;
			const float dx = position.x - tree.base.x;
			const float dy = position.y - tree.base.y;
			if (std::abs(dx) > reach || std::abs(dy) > reach || dx * dx + dy * dy > reach * reach)
				continue;
			if (position.z > tree.base.z + tree.height || position.z + height < tree.base.z - 50.0f)
				continue;
			tree.cooldown = kTreeCooldown;
			if (tree.height < height * kBushHeights) {
				Shake(a_owner, tree, tree.crown, std::max(tree.halfWidth * 1.2f, 48.0f), std::max(tree.height * 0.6f, 64.0f), 0.75f * push);
			} else {
				const RE::NiPoint3 center{ position.x, position.y, std::clamp(position.z + height * 0.75f, tree.base.z, tree.base.z + tree.height) };
				Shake(a_owner, tree, center, std::clamp(height * 0.9f, 64.0f, 220.0f), height * 0.7f, 0.6f * push);
			}
		}
	}
}

void SnowShake::ApplyBlasts(const SnowCover& a_owner)
{
	{
		std::scoped_lock lock(queueLock);
		drainedBlasts.swap(queuedBlasts);
	}
	std::vector<std::pair<float, Tree*>> reached;
	for (const auto& blast : drainedBlasts) {
		if (blast.tree) {
			// A projectile in a tree: the branches round the hit drop their snow.
			const auto found = std::ranges::find(trees, blast.tree, &Tree::id);
			if (found != trees.end())
				Shake(a_owner, *found, blast.position, 110.0f, 140.0f, 0.8f);
			continue;
		}
		reached.clear();
		for (auto& tree : trees) {
			const float dx = tree.base.x - blast.position.x;
			const float dy = tree.base.y - blast.position.y;
			const float distance = std::sqrt(dx * dx + dy * dy);
			const float reach = blast.radius + tree.halfWidth;
			if (distance < reach && std::abs(tree.crown.z - blast.position.z) < blast.radius + tree.height)
				reached.emplace_back(distance / reach, &tree);
		}
		const size_t keep = std::min(reached.size(), kMaxTreesPerBlast);
		std::partial_sort(reached.begin(), reached.begin() + keep, reached.end(), [](const auto& a_lhs, const auto& a_rhs) { return a_lhs.first < a_rhs.first; });
		for (size_t i = 0; i < keep; ++i) {
			auto& tree = *reached[i].second;
			Shake(a_owner, tree, tree.crown, std::max(tree.halfWidth * 1.1f, 64.0f), std::max(tree.height * 0.6f, 64.0f), 1.0f - 0.5f * reached[i].first);
		}
	}
	drainedBlasts.clear();
}

float SnowShake::ClearedAt(const RE::NiPoint3& a_position) const
{
	float cleared = 0.0f;
	for (const auto& patch : patches)
		cleared = std::max(cleared, patch.amount * Falloff(a_position - patch.center, patch.radius, patch.height));
	return cleared;
}

void SnowShake::Shake(const SnowCover& a_owner, Tree& a_tree, const RE::NiPoint3& a_center, float a_radius, float a_height, float a_amount)
{
	const float snow = a_owner.SnowAmountAt(a_center);
	if (snow < kMinSnow || a_amount <= 0.0f)
		return;
	const float fresh = (1.0f - ClearedAt(a_center)) * snow * std::min(a_amount, 1.0f);

	auto merged = std::ranges::find_if(patches, [&](const Patch& a_patch) {
		return a_patch.tree == a_tree.id && a_patch.center.GetDistance(a_center) < a_patch.radius * 0.5f;
	});
	if (merged != patches.end()) {
		merged->amount = std::min(merged->amount + a_amount, 1.0f);
		merged->radius = std::max(merged->radius, a_radius);
		merged->height = std::max(merged->height, a_height);
	} else {
		patches.push_back({ a_tree.id, a_center, a_radius, a_height, std::min(a_amount, 1.0f) });
	}

	auto& particles = globals::features::particleSim;
	if (fresh > 0.05f && particles.loaded)
		particles.QueueSnowDump(a_center, a_radius, a_height, a_tree.base.z, fresh * settings.Strength);
	shakesThisSession.fetch_add(1, std::memory_order_relaxed);
}

void SnowShake::Publish(const RE::NiPoint3& a_eye)
{
	GPUData data{};
	data.Strength = settings.Enabled ? std::clamp(settings.Strength, 0.0f, 1.0f) : 0.0f;
	std::vector<std::pair<float, const Patch*>> order;
	order.reserve(patches.size());
	for (const auto& patch : patches) {
		if (patch.amount > 0.01f)
			order.emplace_back(patch.center.GetSquaredDistance(a_eye), &patch);
	}
	const size_t keep = std::min<size_t>(order.size(), MAX_PATCHES);
	std::partial_sort(order.begin(), order.begin() + keep, order.end(), [](const auto& a_lhs, const auto& a_rhs) { return a_lhs.first < a_rhs.first; });
	for (size_t i = 0; i < keep; ++i) {
		const auto& patch = *order[i].second;
		data.Spheres[i] = float4{ patch.center.x, patch.center.y, patch.center.z, patch.radius };
		data.Shapes[i] = float4{ patch.height, patch.amount, 0.0f, 0.0f };
	}
	data.Count = static_cast<uint32_t>(keep);
	std::scoped_lock lock(publishLock);
	published = data;
}

void SnowShake::CopyGPUData(GPUData& o_data)
{
	std::scoped_lock lock(publishLock);
	o_data = published;
}

void SnowShake::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("shake_enabled"), "Shake snow off trees"), &settings.Enabled);
	if (auto tooltip = Util::HoverTooltipWrapper()) {
		ImGui::TextUnformatted(T(TKEY("shake_enabled_tip"), "Bushes and small trees drop their snow when someone pushes through them, and arrows, spells, explosions and shouts knock it off any tree. Particle Simulation draws the falling snow."));
	}
	Util::DisableGuard disabled(!settings.Enabled);
	ImGui::Checkbox(T(TKEY("shake_actors"), "Shaken by actors"), &settings.Actors);
	ImGui::Checkbox(T(TKEY("shake_impacts"), "Shaken by hits and blasts"), &settings.Impacts);
	ImGui::SliderFloat(T(TKEY("shake_strength"), "Shaken snow cleared"), &settings.Strength, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat(T(TKEY("shake_regrow"), "Regrowth while snowing (minutes)"), &settings.RegrowMinutes, 0.5f, 60.0f, "%.1f");
	if (auto tooltip = Util::HoverTooltipWrapper()) {
		ImGui::TextUnformatted(T(TKEY("shake_regrow_tip"), "Real minutes for fresh snowfall to cover a shaken branch again. Without snowfall it takes eight times longer."));
	}
	uint32_t count = 0;
	{
		std::scoped_lock lock(publishLock);
		count = published.Count;
	}
	ImGui::Checkbox(T(TKEY("shake_roofs"), "Snow slides off roofs"), &settings.Roofs);
	if (auto tooltip = Util::HoverTooltipWrapper()) {
		ImGui::TextUnformatted(T(TKEY("shake_roofs_tip"), "Clumps of snow break off the eaves of nearby buildings: often in the minutes after a snowfall ends, sometimes while it snows, and around midday on clear days."));
	}
	ImGui::Text(T(TKEY("shake_status"), "Trees nearby: %u, shaken patches: %u, shakes this session: %u"), treeCount.load(std::memory_order_relaxed), count, shakesThisSession.load(std::memory_order_relaxed));
	ImGui::Text(T(TKEY("shake_roof_status"), "Roofs nearby: %u, slides this session: %u"), roofCount.load(std::memory_order_relaxed), roofSlides.load(std::memory_order_relaxed));
}

void SnowShake::LoadSettings(const json& a_json)
{
	const Settings defaults{};
	settings.Enabled = a_json.value("Enabled", defaults.Enabled);
	settings.Actors = a_json.value("Actors", defaults.Actors);
	settings.Impacts = a_json.value("Impacts", defaults.Impacts);
	settings.Strength = a_json.value("Strength", defaults.Strength);
	settings.RegrowMinutes = a_json.value("RegrowMinutes", defaults.RegrowMinutes);
	settings.Roofs = a_json.value("Roofs", defaults.Roofs);
	if (!std::isfinite(settings.Strength))
		settings.Strength = defaults.Strength;
	if (!std::isfinite(settings.RegrowMinutes))
		settings.RegrowMinutes = defaults.RegrowMinutes;
	settings.Strength = std::clamp(settings.Strength, 0.0f, 1.0f);
	settings.RegrowMinutes = std::clamp(settings.RegrowMinutes, 0.5f, 60.0f);
}

void SnowShake::SaveSettings(json& o_json) const
{
	o_json["Enabled"] = settings.Enabled;
	o_json["Actors"] = settings.Actors;
	o_json["Impacts"] = settings.Impacts;
	o_json["Strength"] = settings.Strength;
	o_json["RegrowMinutes"] = settings.RegrowMinutes;
	o_json["Roofs"] = settings.Roofs;
}

#undef I18N_KEY_PREFIX

// Plugin API, resolved with GetProcAddress on CommunityShaders.dll. Every call only queues work for the next main
// update, so it is safe from any thread; it does nothing while Snow Cover or snow shake is off.
extern "C" __declspec(dllexport) uint32_t AstralShaders_SnowShakeAPIVersion()
{
	return 1;
}

/** Shakes the snow off every tree within a_radius (world units) of a world position, as an explosion does. */
extern "C" __declspec(dllexport) void AstralShaders_ShakeSnowAt(float a_x, float a_y, float a_z, float a_radius)
{
	if (globals::features::snowCover.loaded && std::isfinite(a_radius) && a_radius > 0.0f)
		globals::features::snowCover.shake.QueueBlast(RE::NiPoint3(a_x, a_y, a_z), std::min(a_radius, 4096.0f));
}

/** Shakes the snow off the branches of one tree reference around a world position, as an arrow strike does. */
extern "C" __declspec(dllexport) void AstralShaders_ShakeTree(uint32_t a_formID, float a_x, float a_y, float a_z)
{
	if (!globals::features::snowCover.loaded)
		return;
	if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_formID); ref && IsTree(ref))
		globals::features::snowCover.shake.QueueImpact(ref, RE::NiPoint3(a_x, a_y, a_z));
}

/** Mud on an actor: 0 (clean) to 1 (caked), or 0 while Snow Deformation or Surface Weather mud is off. */
extern "C" __declspec(dllexport) float AstralShaders_GetActorMud(uint32_t a_formID)
{
	const auto& deformation = globals::features::snowDeformation;
	return deformation.loaded ? deformation.GetActorMud(a_formID).x : 0.0f;
}
