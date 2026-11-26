#include "ActorSnow.h"

#include "../I18n/I18n.h"
#include "Features/SnowCover.h"
#include "Globals.h"
#include "State.h"
#include "Utils/DebugSection.h"
#include "Utils/UI.h"

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	ActorSnow::Settings,
	Enabled,
	AffectPlayer,
	AffectNPCs,
	AffectCreatures,
	Strength,
	AccumulationTime,
	IndoorMeltTime,
	FireMeltTime,
	RainMeltTime,
	ClearSkyMeltTime)

namespace
{
	// Longest gap integrated in one step: an actor seen again after this long is treated as if this much
	// time passed, which already settles any accumulation or melt.
	constexpr float kMaxElapsed = 3600.0f;
	// Seconds for the slush look to follow a change between melting and settling.
	constexpr float kSlushTime = 4.0f;
	// Seconds to wash the snow off in water.
	constexpr float kWaterWashTime = 3.0f;
	constexpr std::size_t kPruneSize = 512;
	// Seconds an actor may go undrawn before its entry is dropped once the map is large.
	constexpr float kPruneAge = 600.0f;

	float WeatherShare(const RE::TESWeather* a_weather, RE::TESWeather::WeatherDataFlag a_flag)
	{
		return a_weather && a_weather->data.flags.any(a_flag) ? 1.0f : 0.0f;
	}

	float Sanitize(float a_value, float a_fallback, float a_min, float a_max)
	{
		return std::isfinite(a_value) ? std::clamp(a_value, a_min, a_max) : a_fallback;
	}

	struct BSLightingShader_SetupGeometry
	{
		static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_renderFlags)
		{
			auto& actorSnow = globals::features::actorSnow;
			if (actorSnow.loaded)
				actorSnow.UpdatePermutation(a_pass);
			func(a_shader, a_pass, a_renderFlags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

void ActorSnow::PostPostLoad()
{
	stl::write_vfunc<0x6, BSLightingShader_SetupGeometry>(RE::VTABLE_BSLightingShader[0]);
	logger::info("[Actor Snow] Installed geometry setup hook");
}

void ActorSnow::GameReset()
{
	actors.clear();
	lastHoursPassed = -1.0f;
}

void ActorSnow::UpdateScene()
{
	const float dt = std::max(*globals::game::deltaTime, 0.0f);
	float elapsed = dt;

	// Waiting, sleeping and fast travel advance the clock without frames; turn the jump into seconds so
	// an actor drawn afterwards integrates it with the conditions it is in now.
	if (const auto* calendar = RE::Calendar::GetSingleton()) {
		const float hoursPassed = calendar->GetHoursPassed();
		if (lastHoursPassed >= 0.0f && hoursPassed > lastHoursPassed) {
			const float timescale = std::max(calendar->GetTimescale(), 1.0f);
			const float realSeconds = (hoursPassed - lastHoursPassed) * 3600.0f / timescale;
			elapsed = std::max(elapsed, std::min(realSeconds, kMaxElapsed));
		}
		lastHoursPassed = hoursPassed;
	}
	clock += elapsed;

	snowfall = 0.0f;
	rainfall = 0.0f;
	if (const auto* sky = RE::Sky::GetSingleton(); sky && sky->mode.get() == RE::Sky::Mode::kFull) {
		const float pct = std::isfinite(sky->currentWeatherPct) ? std::clamp(sky->currentWeatherPct, 0.0f, 1.0f) : 1.0f;
		using Flag = RE::TESWeather::WeatherDataFlag;
		snowfall = WeatherShare(sky->currentWeather, Flag::kSnow) * pct + WeatherShare(sky->lastWeather, Flag::kSnow) * (1.0f - pct);
		rainfall = WeatherShare(sky->currentWeather, Flag::kRainy) * pct + WeatherShare(sky->lastWeather, Flag::kRainy) * (1.0f - pct);
	}

	if (actors.size() > kPruneSize) {
		const float now = clock;
		std::erase_if(actors, [now](const auto& a_entry) { return now - a_entry.second.lastClock > kPruneAge; });
	}
}

bool ActorSnow::IsNearFire(const RE::NiPoint3& a_position) const
{
	const auto& snowCover = globals::features::snowCover;
	if (!snowCover.loaded || !snowCover.fireMeltSettings.Enabled)
		return false;
	const float radiusScale = std::max(snowCover.fireMeltSettings.RadiusScale, 0.0f);
	for (const auto& fire : snowCover.trackedFires) {
		if (fire.strength <= 0.0f)
			continue;
		const float radius = fire.radius * radiusScale;
		if (a_position.GetSquaredDistance(fire.center) < radius * radius)
			return true;
	}
	return false;
}

float4 ActorSnow::GetActorSnow(RE::Actor* a_actor)
{
	const std::uint32_t frame = globals::state->frameCount;
	if (sceneFrame != frame) {
		sceneFrame = frame;
		UpdateScene();
	}

	auto [it, inserted] = actors.try_emplace(a_actor->GetFormID());
	auto& state = it->second;
	if (!inserted && state.frame == frame)
		return state.output;
	state.frame = frame;

	if (inserted) {
		state.lastClock = clock;
		state.isNPC = a_actor->HasKeywordString("ActorTypeNPC");
		// A stable per-actor offset for the coverage pattern, so two guards side by side do not match.
		const std::uint32_t hash = a_actor->GetFormID() * 2654435761u;
		state.seed = static_cast<float>(hash >> 8) / static_cast<float>(1u << 24);
	}

	const bool wanted = a_actor->IsPlayerRef() ? settings.AffectPlayer : (state.isNPC ? settings.AffectNPCs : settings.AffectCreatures);
	const float elapsed = std::clamp(clock - state.lastClock, 0.0f, kMaxElapsed);
	state.lastClock = clock;

	// Signed rate in amount per second: positive settles, negative melts.
	float rate = 0.0f;
	const auto* cell = a_actor->GetParentCell();
	const bool interior = !cell || cell->IsInteriorCell();
	if (!wanted)
		rate = -1.0f / kWaterWashTime;
	else if (a_actor->IsInWater())
		rate = -1.0f / kWaterWashTime;
	else if (interior)
		rate = -1.0f / settings.IndoorMeltTime;
	else if (IsNearFire(a_actor->GetPosition()))
		rate = -1.0f / settings.FireMeltTime;
	else if (snowfall > 0.0f)
		rate = snowfall / settings.AccumulationTime - rainfall / settings.RainMeltTime;
	else if (rainfall > 0.0f)
		rate = -rainfall / settings.RainMeltTime;
	else
		rate = -1.0f / settings.ClearSkyMeltTime;

	state.amount = std::clamp(state.amount + rate * elapsed, 0.0f, 1.0f);
	const float slushTarget = (rate < 0.0f && state.amount > 0.0f) ? 1.0f : 0.0f;
	const float slushStep = std::min(elapsed / kSlushTime, 1.0f);
	state.slush += (slushTarget - state.slush) * slushStep;

	state.output = state.amount > 0.0f ? float4(state.amount, state.seed, state.slush, settings.Strength) : float4(0.0f, 0.0f, 0.0f, 0.0f);
	return state.output;
}

void ActorSnow::UpdatePermutation(RE::BSRenderPass* a_pass)
{
	auto& out = globals::state->permutationData.ActorSnow;
	out = float4(0.0f, 0.0f, 0.0f, 0.0f);
	if (!settings.Enabled || !a_pass || !a_pass->geometry)
		return;
	auto* userData = a_pass->geometry->GetUserData();
	if (!userData || !userData->IsActor())
		return;
	out = GetActorSnow(static_cast<RE::Actor*>(userData));
}

#define I18N_KEY_PREFIX "feature.actor_snow."

void ActorSnow::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("enabled"), "Enabled"), &settings.Enabled);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("enabled_tooltip"), "Snow settles on armour, clothes, hair and creature fur during snowfall. Bare skin stays clear."));

	ImGui::SeparatorText(T(TKEY("who"), "Who"));
	ImGui::Checkbox(T(TKEY("affect_player"), "Player"), &settings.AffectPlayer);
	ImGui::Checkbox(T(TKEY("affect_npcs"), "Characters"), &settings.AffectNPCs);
	ImGui::Checkbox(T(TKEY("affect_creatures"), "Creatures"), &settings.AffectCreatures);

	ImGui::SeparatorText(T(TKEY("look"), "Look"));
	ImGui::SliderFloat(T(TKEY("strength"), "Strength"), &settings.Strength, 0.0f, 1.0f, "%.2f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("strength_tooltip"), "How much of the up-facing surfaces is covered once the snow has fully built up."));

	ImGui::SeparatorText(T(TKEY("timing"), "Timing"));
	ImGui::SliderFloat(T(TKEY("accumulation_time"), "Build-Up Time (s)"), &settings.AccumulationTime, 10.0f, 1800.0f, "%.0f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("accumulation_time_tooltip"), "Seconds of snowfall for a character standing outside to be fully covered."));
	ImGui::SliderFloat(T(TKEY("indoor_melt_time"), "Indoor Melt Time (s)"), &settings.IndoorMeltTime, 5.0f, 1800.0f, "%.0f");
	ImGui::SliderFloat(T(TKEY("fire_melt_time"), "Fire Melt Time (s)"), &settings.FireMeltTime, 1.0f, 600.0f, "%.0f");
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("fire_melt_time_tooltip"), "Uses the fires Snow Cover tracks and its melt radius."));
	ImGui::SliderFloat(T(TKEY("rain_melt_time"), "Rain Melt Time (s)"), &settings.RainMeltTime, 5.0f, 1800.0f, "%.0f");
	ImGui::SliderFloat(T(TKEY("clear_sky_melt_time"), "Melt Time After Snowfall (s)"), &settings.ClearSkyMeltTime, 30.0f, 7200.0f, "%.0f");
}

void ActorSnow::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;

	ImGui::Text(T(TKEY("debug_snowfall"), "Snowfall: %.2f  Rain: %.2f"), snowfall, rainfall);
	ImGui::Text(T(TKEY("debug_tracked"), "Tracked actors: %u"), static_cast<std::uint32_t>(actors.size()));
	if (auto* player = RE::PlayerCharacter::GetSingleton()) {
		if (auto it = actors.find(player->GetFormID()); it != actors.end())
			ImGui::Text(T(TKEY("debug_player"), "Player snow: %.2f  slush: %.2f"), it->second.amount, it->second.slush);
	}
	if (Util::Button(T(TKEY("debug_clear"), "Clear All Snow")))
		actors.clear();
}

#undef I18N_KEY_PREFIX

void ActorSnow::LoadSettings(json& o_json)
{
	settings = o_json;
	const Settings defaults{};
	settings.Strength = Sanitize(settings.Strength, defaults.Strength, 0.0f, 1.0f);
	settings.AccumulationTime = Sanitize(settings.AccumulationTime, defaults.AccumulationTime, 10.0f, 1800.0f);
	settings.IndoorMeltTime = Sanitize(settings.IndoorMeltTime, defaults.IndoorMeltTime, 5.0f, 1800.0f);
	settings.FireMeltTime = Sanitize(settings.FireMeltTime, defaults.FireMeltTime, 1.0f, 600.0f);
	settings.RainMeltTime = Sanitize(settings.RainMeltTime, defaults.RainMeltTime, 5.0f, 1800.0f);
	settings.ClearSkyMeltTime = Sanitize(settings.ClearSkyMeltTime, defaults.ClearSkyMeltTime, 30.0f, 7200.0f);
}

void ActorSnow::SaveSettings(json& o_json)
{
	o_json = settings;
}

void ActorSnow::RestoreDefaultSettings()
{
	settings = {};
}
