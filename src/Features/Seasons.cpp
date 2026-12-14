#include "Seasons.h"

#include "../I18n/I18n.h"
#include "GpuPass.h"
#include "Globals.h"
#include "State.h"
#include "Utils/DebugSection.h"
#include "Utils/UI.h"
#include "Utils/Game.h"
#include "WetnessEffects.h"

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	Seasons::Settings,
	Enabled,
	AffectTrees,
	KeepConifersGreen,
	AffectTreeLOD,
	AffectGrass,
	SpringStrength,
	SummerStrength,
	AutumnStrength,
	WinterStrength,
	PatchSize,
	Particles,
	ParticleLeaves,
	ParticlePollen,
	ParticleSeeds,
	ParticleDensity,
	ParticleSize,
	ParticleDistance,
	ParticleMaxCount)

namespace
{
	// Mirrors Seasons::Flag* in Seasons.hlsli.
	constexpr std::uint32_t kFlagTrees = 1u << 0;
	constexpr std::uint32_t kFlagTreeLOD = 1u << 1;
	constexpr std::uint32_t kFlagGrass = 1u << 2;
	constexpr std::uint32_t kFlagKeepConifers = 1u << 3;  // Mirrors SeasonsKeepConifersFlag in Seasons.hlsli

	constexpr float kMinPatchSize = 256.0f;
	constexpr float kMaxPatchSize = 16384.0f;

	// Particle settings bounds. kMaxParticleCount must not exceed kParticleSlots in Seasons/SeasonsParticles.cpp.
	constexpr float kMaxParticleDensity = 2.0f;
	constexpr float kMinParticleSize = 0.5f;
	constexpr float kMaxParticleSize = 2.0f;
	constexpr float kMinParticleDistance = 1000.0f;
	constexpr float kMaxParticleDistance = 4000.0f;
	constexpr uint32_t kMinParticleCount = 250;
	constexpr uint32_t kMaxParticleCount = 8000;

	float Sanitize(float a_value, float a_fallback, float a_min, float a_max)
	{
		return std::isfinite(a_value) ? std::clamp(a_value, a_min, a_max) : a_fallback;
	}

	float SmoothStep(float a_edge0, float a_edge1, float a_x)
	{
		const float t = std::clamp((a_x - a_edge0) / (a_edge1 - a_edge0), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	// A season that rises over [a_riseStart, a_riseEnd], holds, and fades over [a_fallStart, a_fallEnd], in
	// months from the start of Morning Star. Bounds may pass 12 to wrap into the next year.
	float Season(float a_month, float a_riseStart, float a_riseEnd, float a_fallStart, float a_fallEnd)
	{
		const auto at = [&](float m) { return SmoothStep(a_riseStart, a_riseEnd, m) * (1.0f - SmoothStep(a_fallStart, a_fallEnd, m)); };
		return std::max(at(a_month), at(a_month + 12.0f));
	}

	constexpr std::uint32_t kEvergreenFlag = static_cast<std::uint32_t>(State::ExtraShaderDescriptors::SeasonsEvergreen);
	constexpr std::uint32_t kFoliageFlag = static_cast<std::uint32_t>(State::ExtraShaderDescriptors::SeasonsFoliage);
	constexpr std::uint32_t kGrassFlag = static_cast<std::uint32_t>(State::ExtraShaderDescriptors::SeasonsGrass);
	// Stone is the grass bit without the foliage bit: grass statics always carry both, so the pair stays unambiguous.
	constexpr std::uint32_t kStoneFlag = kGrassFlag;

	struct BSLightingShader_SetupGeometry
	{
		static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_renderFlags)
		{
			auto& seasons = globals::features::seasons;
			if (seasons.loaded) {
				CS_CPU_COUNTER("Seasons::CPU Draw Hooks");
				seasons.UpdatePermutation(a_pass);
			}
			func(a_shader, a_pass, a_renderFlags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

void Seasons::PostPostLoad()
{
	stl::write_vfunc<0x6, BSLightingShader_SetupGeometry>(RE::VTABLE_BSLightingShader[0]);
	logger::info("[Seasons] Installed geometry setup hook");
	InstallParticleHooks();
}

void Seasons::DataLoaded()
{
	evergreenTrees.clear();
	scanEvergreenTrees.clear();
}

bool Seasons::IsEvergreenModel(std::string_view a_model)
{
	std::string lower(a_model);
	std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	static constexpr std::array<std::string_view, 11> kConifers{ "pine", "spruce", "conifer", "cedar", "hemlock", "juniper", "yew", "cypress", "evergreen", "redwood", "sequoia" };
	for (const auto word : kConifers)
		if (lower.find(word) != std::string::npos)
			return true;
	// "fir", but not "fire" (burnt trees, campfire props).
	for (auto at = lower.find("fir"); at != std::string::npos; at = lower.find("fir", at + 1))
		if (at + 3 >= lower.size() || lower[at + 3] != 'e')
			return true;
	return false;
}

void Seasons::UpdatePermutation(RE::BSRenderPass* a_pass)
{
	auto& extra = globals::state->permutationData.ExtraShaderDescriptor;
	extra &= ~(kEvergreenFlag | kFoliageFlag | kGrassFlag);
	if (!a_pass || !a_pass->geometry)
		return;
	const bool vegetation = settings.Enabled && settings.AffectTrees;
	const auto& wetness = globals::features::wetnessEffects;
	const bool stone = wetness.loaded && (wetness.surfaceWeather.Moss > 0.0f || wetness.surfaceWeather.Lichen > 0.0f);
	if (!vegetation && !stone)
		return;
	auto* reference = Util::GetOwnerReference(a_pass->geometry);
	auto* base = reference ? reference->GetBaseObject() : nullptr;
	if (!base)
		return;
	auto [it, inserted] = evergreenTrees.try_emplace(base->GetFormID(), Vegetation::None);
	if (inserted) {
		const auto* model = base->As<RE::TESModel>();
		const char* path = model ? model->GetModel() : nullptr;
		if (path && *path) {
			const bool tree = base->GetFormType() == RE::FormType::Tree;
			if (IsEvergreenModel(path))
				it->second = tree ? Vegetation::Evergreen : Vegetation::None;
			else if (tree)
				it->second = Vegetation::Broadleaf;
			else if (IsStoneModel(path))
				it->second = Vegetation::Stone;
			else if (IsFoliageModel(path)) {
				// Grass placed as a static (cliff grass) takes the grass palette, so it matches the grass around it.
				std::string lower(path);
				std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				it->second = lower.find("grass") != std::string::npos ? Vegetation::Grass : Vegetation::Foliage;
			}
		}
	}
	if (it->second == Vegetation::Stone) {
		if (stone)
			extra |= kStoneFlag;
		return;
	}
	if (!vegetation)
		return;
	if (it->second == Vegetation::Evergreen && settings.KeepConifersGreen)
		extra |= kEvergreenFlag;
	else if (it->second == Vegetation::Foliage)
		extra |= kFoliageFlag;
	else if (it->second == Vegetation::Grass)
		extra |= kFoliageFlag | kGrassFlag;
}

bool Seasons::IsStoneModel(std::string_view a_model)
{
	std::string lower(a_model);
	std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	// Ice, volcanic rock and worked metal grow nothing; Dwemer ruins are metal-clad.
	static constexpr std::array<std::string_view, 9> kNot{ "glacier", "ice\\", "icecliff", "iceberg", "lava", "volcanic", "ashpile", "dwemer", "dwarven" };
	for (const auto word : kNot)
		if (lower.find(word) != std::string::npos)
			return false;
	static constexpr std::array<std::string_view, 12> kStone{ "rocks\\", "rock", "boulder", "cliff", "mountain", "ruins", "stonewall", "stonebridge", "standingstone", "cairn", "nordicruin", "fortwall" };
	for (const auto word : kStone)
		if (lower.find(word) != std::string::npos)
			return true;
	return false;
}

bool Seasons::IsFoliageModel(std::string_view a_model)
{
	std::string lower(a_model);
	std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	// Moss, lichen and mushrooms are not seasonal; flowers' petals are not green and the shader only shifts greens.
	static constexpr std::array<std::string_view, 3> kNot{ "moss", "lichen", "mushroom" };
	for (const auto word : kNot)
		if (lower.find(word) != std::string::npos)
			return false;
	static constexpr std::array<std::string_view, 13> kPlants{ "plants\\", "plants/", "shrub", "bush", "fern", "ivy", "vine", "hedge", "foliage", "leaves", "reed", "grass", "clover" };
	for (const auto word : kPlants)
		if (lower.find(word) != std::string::npos)
			return true;
	return false;
}

float Seasons::GetMonth()
{
	const auto* calendar = RE::Calendar::GetSingleton();
	if (!calendar || !calendar->gameMonth || !calendar->gameDay)
		return -1.0f;
	// Same clock as Snow Cover's seasonal snow line, so the two agree on the date.
	const auto time = calendar->GetTime();
	const float month = static_cast<float>(time.tm_mon + (time.tm_mday + (time.tm_hour + time.tm_min / 60.0) / 24.0) / 32.0);
	return std::isfinite(month) ? std::clamp(month, 0.0f, 12.0f) : -1.0f;
}

float4 Seasons::GetCurves(float a_month)
{
	if (a_month < 0.0f)
		return { 0.0f, 0.0f, 0.0f, 0.0f };
	// Months: 0 Morning Star, 2 First Seed, 5 Midyear, 7 Last Seed, 8 Hearthfire, 9 Frostfall, 10 Sun's Dusk, 11 Evening Star.
	return {
		Season(a_month, 2.0f, 2.8f, 4.2f, 5.2f),     // spring: fresh growth, First Seed to Second Seed
		Season(a_month, 6.2f, 7.2f, 8.4f, 9.2f),     // late summer: grass ripens, Sun's Height to Hearthfire
		Season(a_month, 7.8f, 9.0f, 10.3f, 11.2f),   // autumn: Hearthfire to Sun's Dusk
		Season(a_month, 10.6f, 11.6f, 13.8f, 15.0f)  // winter: Evening Star to Sun's Dawn
	};
}

Seasons::GPUSettings Seasons::GetCommonBufferData()
{
	GPUSettings data{};
	if (!loaded || !settings.Enabled)
		return data;

	const float4 curves = GetCurves(debugMonth >= 0.0f ? debugMonth : GetMonth());
	data.Amounts = {
		curves.x * settings.SpringStrength,
		curves.y * settings.SummerStrength,
		curves.z * settings.AutumnStrength,
		curves.w * settings.WinterStrength
	};
	data.Flags = (settings.AffectTrees ? kFlagTrees : 0u) | (settings.AffectTreeLOD ? kFlagTreeLOD : 0u) | (settings.AffectGrass ? kFlagGrass : 0u) |
	             (settings.KeepConifersGreen ? kFlagKeepConifers : 0u);
	data.InvPatchSize = 1.0f / std::clamp(settings.PatchSize, kMinPatchSize, kMaxPatchSize);
	FillTreeGrid(data);
	return data;
}

#define I18N_KEY_PREFIX "feature.seasons."

void Seasons::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("enabled"), "Enabled"), &settings.Enabled);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("enabled_tooltip"), "Foliage follows the in-game month. Changes show on the next frame, no restart needed."));

	ImGui::SeparatorText(T(TKEY("what"), "What Changes"));
	ImGui::Checkbox(T(TKEY("affect_trees"), "Trees"), &settings.AffectTrees);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("affect_trees_tooltip"), "Tree leaves, and TruePBR materials flagged as foliage."));
	{
		Util::DisableGuard disable(!settings.AffectTrees);
		ImGui::Checkbox(T(TKEY("keep_conifers_green"), "Keep Conifers Green"), &settings.KeepConifersGreen);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("keep_conifers_green_tooltip"), "Pines, spruces, firs, cedars and junipers keep their green all year, recognised by model name. Off: every tree turns yellow, orange and red in autumn."));
	}
	ImGui::Checkbox(T(TKEY("affect_tree_lod"), "Tree LOD"), &settings.AffectTreeLOD);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("affect_tree_lod_tooltip"), "Distant tree billboards, and object LOD trees when Snow Cover is loaded (it recognises them)."));
	ImGui::Checkbox(T(TKEY("affect_grass"), "Grass"), &settings.AffectGrass);

	ImGui::SeparatorText(T(TKEY("strength"), "Strength"));
	ImGui::SliderFloat(T(TKEY("spring_strength"), "Spring"), &settings.SpringStrength, 0.0f, 1.0f, "%.2f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("spring_strength_tooltip"), "First Seed to Second Seed: livelier, slightly yellower greens."));
	ImGui::SliderFloat(T(TKEY("summer_strength"), "Late Summer"), &settings.SummerStrength, 0.0f, 1.0f, "%.2f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("summer_strength_tooltip"), "Sun's Height to Hearthfire: grass ripens toward straw, leaves dull a little."));
	ImGui::SliderFloat(T(TKEY("autumn_strength"), "Autumn"), &settings.AutumnStrength, 0.0f, 1.0f, "%.2f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("autumn_strength_tooltip"), "Hearthfire to Sun's Dusk: leaves turn yellow, orange and red, grass turns golden."));
	ImGui::SliderFloat(T(TKEY("winter_strength"), "Winter"), &settings.WinterStrength, 0.0f, 1.0f, "%.2f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("winter_strength_tooltip"), "Evening Star to Sun's Dawn: dormant browns on leaves and grass."));

	ImGui::SeparatorText(T(TKEY("variation"), "Variation"));
	ImGui::SliderFloat(T(TKEY("patch_size"), "Grove Size"), &settings.PatchSize, kMinPatchSize, kMaxPatchSize, "%.0f", ImGuiSliderFlags_Logarithmic);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("patch_size_tooltip"), "Distance over which trees and grass turn at a different time and in a different colour, in world units (about 70 per metre)."));

	ImGui::SeparatorText(T(TKEY("particles_header"), "Seasonal Particles"));
	ImGui::Checkbox(T(TKEY("particles"), "Seasonal Particles"), &settings.Particles);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("particles_tooltip"), "Leaves, pollen and seeds in the air around you, outdoors only. They follow the season, the wind and the weather: rain grounds pollen and seeds, a strong wind strips more leaves."));
	{
		Util::DisableGuard disable(!settings.Particles);
		ImGui::Checkbox(T(TKEY("particle_leaves"), "Autumn Leaves"), &settings.ParticleLeaves);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("particle_leaves_tooltip"), "Yellow, orange and red leaves in the colours of the groves above them, falling thickest under broadleaf trees and settling on the ground."));
		ImGui::Checkbox(T(TKEY("particle_pollen"), "Spring Pollen and Petals"), &settings.ParticlePollen);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("particle_pollen_tooltip"), "Sparse, slow pollen that glows against the sun, and a few pale petals."));
		ImGui::Checkbox(T(TKEY("particle_seeds"), "Late Summer Seeds"), &settings.ParticleSeeds);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("particle_seeds_tooltip"), "Sparse thistle and dandelion fluff riding the wind."));
		ImGui::SliderFloat(T(TKEY("particle_density"), "Density"), &settings.ParticleDensity, 0.0f, kMaxParticleDensity, "%.2f");
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("particle_density_tooltip"), "How many particles the season asks for, before the cap below."));
		ImGui::SliderFloat(T(TKEY("particle_size"), "Size"), &settings.ParticleSize, kMinParticleSize, kMaxParticleSize, "%.2f");
		ImGui::SliderFloat(T(TKEY("particle_distance"), "Distance"), &settings.ParticleDistance, kMinParticleDistance, kMaxParticleDistance, "%.0f");
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("particle_distance_tooltip"), "Particles live within this distance of the camera and fade out toward it, in world units (about 70 per metre)."));
		ImGui::SliderScalar(T(TKEY("particle_max_count"), "Maximum Particles"), ImGuiDataType_U32, &settings.ParticleMaxCount, &kMinParticleCount, &kMaxParticleCount, "%u", ImGuiSliderFlags_AlwaysClamp);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("particle_max_count_tooltip"), "Hard cap on live particles. The GPU cost grows with it, mostly when many are close to the camera."));
	}
}

void Seasons::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;

	const float month = GetMonth();
	ImGui::Text(T(TKEY("debug_month"), "Calendar month: %.2f (0 = Morning Star, 8 = Hearthfire)"), month);
	const auto data = GetCommonBufferData();
	ImGui::Text(T(TKEY("debug_amounts"), "Spring %.2f  Late summer %.2f  Autumn %.2f  Winter %.2f"), data.Amounts.x, data.Amounts.y, data.Amounts.z, data.Amounts.w);

	std::size_t evergreen = 0;
	std::size_t foliage = 0;
	for (const auto& [form, kind] : evergreenTrees) {
		evergreen += kind == Vegetation::Evergreen ? 1 : 0;
		foliage += kind == Vegetation::Foliage || kind == Vegetation::Grass ? 1 : 0;
	}
	ImGui::Text(T(TKEY("debug_trees"), "Models seen: %u, evergreen trees (kept green): %u, other vegetation: %u"), static_cast<std::uint32_t>(evergreenTrees.size()), static_cast<std::uint32_t>(evergreen), static_cast<std::uint32_t>(foliage));

	bool overrideMonth = debugMonth >= 0.0f;
	if (ImGui::Checkbox(T(TKEY("debug_override"), "Preview Another Month"), &overrideMonth))
		debugMonth = overrideMonth ? std::max(month, 0.0f) : -1.0f;
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("debug_override_tooltip"), "Shows the foliage of the month below instead of the calendar's. Not saved."));
	if (overrideMonth)
		ImGui::SliderFloat(T(TKEY("debug_preview_month"), "Month"), &debugMonth, 0.0f, 11.99f, "%.2f");

	DrawParticleDebug();
}

#undef I18N_KEY_PREFIX

void Seasons::LoadSettings(json& o_json)
{
	settings = o_json;
	const Settings defaults{};
	settings.SpringStrength = Sanitize(settings.SpringStrength, defaults.SpringStrength, 0.0f, 1.0f);
	settings.SummerStrength = Sanitize(settings.SummerStrength, defaults.SummerStrength, 0.0f, 1.0f);
	settings.AutumnStrength = Sanitize(settings.AutumnStrength, defaults.AutumnStrength, 0.0f, 1.0f);
	settings.WinterStrength = Sanitize(settings.WinterStrength, defaults.WinterStrength, 0.0f, 1.0f);
	settings.PatchSize = Sanitize(settings.PatchSize, defaults.PatchSize, kMinPatchSize, kMaxPatchSize);
	settings.ParticleDensity = Sanitize(settings.ParticleDensity, defaults.ParticleDensity, 0.0f, kMaxParticleDensity);
	settings.ParticleSize = Sanitize(settings.ParticleSize, defaults.ParticleSize, kMinParticleSize, kMaxParticleSize);
	settings.ParticleDistance = Sanitize(settings.ParticleDistance, defaults.ParticleDistance, kMinParticleDistance, kMaxParticleDistance);
	settings.ParticleMaxCount = std::clamp(settings.ParticleMaxCount, kMinParticleCount, kMaxParticleCount);
}

void Seasons::SaveSettings(json& o_json)
{
	o_json = settings;
}

void Seasons::RestoreDefaultSettings()
{
	settings = {};
}
