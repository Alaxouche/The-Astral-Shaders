#include "ActorSnow.h"
#include "GpuPass.h"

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
	SnowyGroundDusting,
	Strength,
	AccumulationTime,
	IndoorMeltTime,
	FireMeltTime,
	RainMeltTime,
	ClearSkyMeltTime,
	Wetness,
	WetnessStrength,
	SoakTime,
	IndoorDryTime,
	FireDryTime,
	ClearSkyDryTime)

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
	// Snow kept between snowfalls where the ground is fully snowed over: blown snow and what falls off branches.
	constexpr float kGroundDusting = 0.35f;
	// Snowfall an actor met for the first time is assumed to have been out in, as a share of full accumulation.
	constexpr float kFirstSightMin = 0.5f;
	// Seconds in water to soak through.
	constexpr float kSwimSoakTime = 1.0f;
	// Wetness a swimmer climbs out with; above the dripping-wet look the rain gives.
	constexpr float kSwimWetness = 1.0f;
	// Wetness steady rain holds an actor at; swimming soaks further.
	constexpr float kRainWetness = 0.85f;
	// Waterline of a swimmer above the feet, in game units: above any actor's head, so the whole body is soaked.
	constexpr float kSwimWaterline = 1024.0f;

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
			if (actorSnow.loaded) {
				CS_CPU_COUNTER("ActorSnow::CPU Draw Hooks");
				actorSnow.UpdatePermutation(a_pass);
			}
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

	const auto& snowCover = globals::features::snowCover;
	snowyGround = settings.SnowyGroundDusting && snowCover.loaded && snowCover.wsettings.EnableSnowCover;

	if (actors.size() > kPruneSize) {
		const double now = clock;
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

float ActorSnow::GetGroundSnow(RE::Actor* a_actor) const
{
	if (!snowyGround)
		return 0.0f;
	const float env = globals::features::snowCover.GetEnvironmentSnowAmount(a_actor->GetPosition());
	return std::isfinite(env) ? std::clamp(env, 0.0f, 1.0f) : 0.0f;
}

float ActorSnow::GetWadeDepth(RE::Actor* a_actor, float a_maxDepth)
{
	// The water system sets currentWaterType and relevantWaterHeight while the reference overlaps a water volume.
	// Not TESObjectREFR::GetWaterHeight: with no volume it falls back to the cell's water plane, which lies above
	// dry ground in many cells.
	const auto* loaded = a_actor->loadedData;
	if (!loaded || !loaded->currentWaterType)
		return 0.0f;
	const float depth = loaded->relevantWaterHeight - a_actor->GetPositionZ();
	return std::isfinite(depth) && depth > 0.0f ? std::min(depth, a_maxDepth) : 0.0f;
}

const ActorSnow::ActorState& ActorSnow::UpdateActor(RE::Actor* a_actor)
{
	const std::uint32_t frame = globals::state->frameCount;
	if (sceneFrame != frame) {
		sceneFrame = frame;
		UpdateScene();
	}

	auto [it, inserted] = actors.try_emplace(a_actor->GetFormID());
	auto& state = it->second;
	if (!inserted && state.frame == frame)
		return state;
	state.frame = frame;

	const std::uint32_t hash = a_actor->GetFormID() * 2654435761u;
	if (inserted) {
		state.lastClock = clock;
		state.isNPC = a_actor->HasKeywordString("ActorTypeNPC");
		// A stable per-actor offset for the coverage pattern, so two guards side by side do not match.
		state.seed = static_cast<float>(hash >> 8) / static_cast<float>(1u << 24);
	}

	const bool wanted = a_actor->IsPlayerRef() ? settings.AffectPlayer : (state.isNPC ? settings.AffectNPCs : settings.AffectCreatures);
	const float elapsed = static_cast<float>(std::clamp(clock - state.lastClock, 0.0, static_cast<double>(kMaxElapsed)));
	state.lastClock = clock;

	const auto* cell = a_actor->GetParentCell();
	const bool interior = !cell || cell->IsInteriorCell();
	// Swimming, not TESObjectREFR::IsInWater: that compares the cell's water height with the feet and is true
	// on land wherever a cell's water plane sits above the ground, which washed the snow off every 3 s.
	const auto* actorState = a_actor->AsActorState();
	const bool inWater = actorState && actorState->IsSwimming();
	const bool nearFire = !interior && !inWater && IsNearFire(a_actor->GetPosition());
	const bool exposed = wanted && !interior && !inWater && !nearFire;
	state.ground = exposed ? GetGroundSnow(a_actor) : 0.0f;
	const float dusting = kGroundDusting * state.ground;

	// An actor seen for the first time was not born now: out in a snowfall or on snowy ground, it carries the snow
	// it would have gathered there. Otherwise the guard met in a blizzard stayed clean for the first minute.
	if (inserted && exposed) {
		const float share = kFirstSightMin + (1.0f - kFirstSightMin) * static_cast<float>(hash & 0xFF) / 255.0f;
		state.amount = std::max(dusting, snowfall * share);
	}

	// Signed rate in amount per second: positive settles, negative melts.
	float rate = 0.0f;
	if (!wanted) {
		rate = -1.0f / kWaterWashTime;
		state.condition = Condition::NotAffected;
	} else if (inWater) {
		rate = -1.0f / kWaterWashTime;
		state.condition = Condition::Swimming;
	} else if (interior) {
		rate = -1.0f / settings.IndoorMeltTime;
		state.condition = Condition::Interior;
	} else if (nearFire) {
		rate = -1.0f / settings.FireMeltTime;
		state.condition = Condition::NearFire;
	} else if (snowfall > 0.0f) {
		rate = snowfall / settings.AccumulationTime - rainfall / settings.RainMeltTime;
		state.condition = Condition::Snowfall;
	} else if (rainfall > 0.0f) {
		rate = -rainfall / settings.RainMeltTime;
		state.condition = Condition::Rain;
	} else {
		// Snow blown about on snowy ground settles up to the dusting; above it, the snow melts slowly.
		rate = state.amount > dusting ? -1.0f / settings.ClearSkyMeltTime : 0.5f / settings.AccumulationTime;
		state.condition = Condition::Clear;
	}

	float amount = state.amount + rate * elapsed;
	// The dry clear-sky cases settle on the dusting instead of crossing it.
	if (exposed && snowfall <= 0.0f && rainfall <= 0.0f)
		amount = state.amount > dusting ? std::max(amount, dusting) : std::min(amount, dusting);
	state.amount = std::clamp(amount, 0.0f, 1.0f);
	const float slushTarget = (rate < 0.0f && state.amount > dusting + 0.01f) ? 1.0f : 0.0f;
	const float slushStep = std::min(elapsed / kSlushTime, 1.0f);
	state.slush += (slushTarget - state.slush) * slushStep;

	if (debugForceSnow && wanted)
		state.output = float4(1.0f, state.seed, 0.0f, 1.0f);
	else
		state.output = state.amount > 0.0f ? float4(state.amount, state.seed, state.slush, settings.Strength) : float4(0.0f, 0.0f, 0.0f, 0.0f);
	if (snowyActorsFrame != frame) {
		snowyActorsFrame = frame;
		snowyActors = 0;
	}
	if (state.output.x > 0.0f)
		++snowyActors;

	// Wetness: swimming soaks at once, rain soaks up to kRainWetness, and the actor dries indoors, by a
	// fire or outdoors without rain. Snowfall neither wets nor dries: melting snow stands in for the sun.
	const bool wetWanted = wanted && settings.Wetness;
	const bool rainExposed = exposed && rainfall > 0.0f;
	if (inserted && wetWanted) {
		if (inWater)
			state.wetness = kSwimWetness;
		else if (rainExposed)
			state.wetness = rainfall * kRainWetness;
	}
	float wetness = state.wetness;
	if (!wetWanted)
		wetness = 0.0f;
	else if (inWater)
		wetness += elapsed / kSwimSoakTime;
	else if (nearFire)
		wetness -= elapsed / settings.FireDryTime;
	else if (interior)
		wetness -= elapsed / settings.IndoorDryTime;
	else if (rainExposed) {
		const float target = rainfall * kRainWetness;
		// Rain wets up to its level and does not dry a swimmer who climbs out above it.
		if (wetness < target)
			wetness = std::min(wetness + rainfall * elapsed / settings.SoakTime, target);
	} else if (snowfall <= 0.0f)
		wetness -= elapsed / settings.ClearSkyDryTime;
	state.wetness = std::clamp(wetness, 0.0f, 1.0f);

	// Wading soaks the body up to the water: the line stays at the deepest water reached until those parts dry,
	// so a character who crossed a river walks on with wet legs. A swimmer is soaked to the top.
	const float wade = !wetWanted ? 0.0f : (inWater ? kSwimWaterline : GetWadeDepth(a_actor, kSwimWaterline));
	if (!wetWanted) {
		state.wadeWetness = 0.0f;
	} else if (wade > 0.0f) {
		state.waterline = state.wadeWetness > 0.0f ? std::max(state.waterline, wade) : wade;
		state.wadeWetness = std::min(state.wadeWetness + elapsed / kSwimSoakTime, 1.0f);
	} else if (state.wadeWetness > 0.0f) {
		float dryTime = 0.0f;
		if (nearFire)
			dryTime = settings.FireDryTime;
		else if (interior)
			dryTime = settings.IndoorDryTime;
		else if (!rainExposed && snowfall <= 0.0f)
			dryTime = settings.ClearSkyDryTime;
		if (dryTime > 0.0f)
			state.wadeWetness = std::max(state.wadeWetness - elapsed / dryTime, 0.0f);
	}
	if (state.wadeWetness <= 0.0f)
		state.waterline = 0.0f;

	if (debugForceWet && wetWanted)
		state.wetOutput = float4(1.0f, settings.WetnessStrength, 0.0f, 0.0f);
	else if (state.wetness > 0.0f || state.wadeWetness > 0.0f)
		state.wetOutput = float4(state.wetness, settings.WetnessStrength, a_actor->GetPositionZ() + state.waterline, state.wadeWetness);
	else
		state.wetOutput = float4(0.0f, 0.0f, 0.0f, 0.0f);
	return state;
}

void ActorSnow::UpdatePermutation(RE::BSRenderPass* a_pass)
{
	auto& data = globals::state->permutationData;
	data.ActorSnow = float4(0.0f, 0.0f, 0.0f, 0.0f);
	data.ActorWetness = float4(0.0f, 0.0f, 0.0f, 0.0f);
	if (!settings.Enabled || !a_pass || !a_pass->geometry)
		return;
	auto* userData = a_pass->geometry->GetUserData();
	if (!userData || !userData->IsActor())
		return;
	const auto& state = UpdateActor(static_cast<RE::Actor*>(userData));
	data.ActorSnow = state.output;
	data.ActorWetness = state.wetOutput;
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

	ImGui::SeparatorText(T(TKEY("snow_cover"), "Snow Cover"));
	ImGui::Checkbox(T(TKEY("snowy_ground_dusting"), "Dusting on Snowy Ground"), &settings.SnowyGroundDusting);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("snowy_ground_dusting_tooltip"), "Outdoors where Snow Cover lays snow on the ground, characters keep a light dusting between snowfalls. Needs Snow Cover in this worldspace."));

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

	ImGui::SeparatorText(T(TKEY("wetness"), "Wetness"));
	ImGui::Checkbox(T(TKEY("wetness_enabled"), "Wet Characters"), &settings.Wetness);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("wetness_enabled_tooltip"), "Rain and swimming soak characters, and wading soaks them up to the water line: darker hair and cloth, glossier skin and armour. They stay wet after going inside and dry off over time. Needs Wetness Effects."));
	{
		Util::DisableGuard disable(!settings.Wetness);
		ImGui::SliderFloat(T(TKEY("wetness_strength"), "Wet Look Strength"), &settings.WetnessStrength, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat(T(TKEY("soak_time"), "Soak Time in Rain (s)"), &settings.SoakTime, 5.0f, 600.0f, "%.0f");
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::Text("%s", T(TKEY("soak_time_tooltip"), "Seconds of heavy rain to soak a character through. Swimming soaks at once."));
		ImGui::SliderFloat(T(TKEY("indoor_dry_time"), "Indoor Dry Time (s)"), &settings.IndoorDryTime, 10.0f, 3600.0f, "%.0f");
		ImGui::SliderFloat(T(TKEY("fire_dry_time"), "Fire Dry Time (s)"), &settings.FireDryTime, 2.0f, 600.0f, "%.0f");
		ImGui::SliderFloat(T(TKEY("clear_sky_dry_time"), "Dry Time After Rain (s)"), &settings.ClearSkyDryTime, 10.0f, 3600.0f, "%.0f");
	}
}

void ActorSnow::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;

	ImGui::Text(T(TKEY("debug_snowfall"), "Snowfall: %.2f  Rain: %.2f"), snowfall, rainfall);
	ImGui::Text(T(TKEY("debug_tracked_snowy"), "Tracked actors: %u, drawn with snow last frame: %u"), static_cast<std::uint32_t>(actors.size()), snowyActors);
	ImGui::Text("%s", snowyGround ? T(TKEY("debug_snow_cover_on"), "Snow Cover ground snow: used") : T(TKEY("debug_snow_cover_off"), "Snow Cover ground snow: not available here"));
	if (auto* player = RE::PlayerCharacter::GetSingleton()) {
		if (auto it = actors.find(player->GetFormID()); it != actors.end()) {
			ImGui::Text(T(TKEY("debug_player_ground"), "Player snow: %.2f  slush: %.2f  ground: %.2f"), it->second.amount, it->second.slush, it->second.ground);
			const char* condition = T(TKEY("debug_condition_clear"), "clear sky");
			switch (it->second.condition) {
			case Condition::NotAffected:
				condition = T(TKEY("debug_condition_not_affected"), "not affected (Who settings)");
				break;
			case Condition::Swimming:
				condition = T(TKEY("debug_condition_swimming"), "swimming");
				break;
			case Condition::Interior:
				condition = T(TKEY("debug_condition_interior"), "interior");
				break;
			case Condition::NearFire:
				condition = T(TKEY("debug_condition_fire"), "near a fire");
				break;
			case Condition::Snowfall:
				condition = T(TKEY("debug_condition_snowfall"), "snowfall");
				break;
			case Condition::Rain:
				condition = T(TKEY("debug_condition_rain"), "rain");
				break;
			default:
				break;
			}
			ImGui::Text(T(TKEY("debug_player_condition"), "Player condition: %s"), condition);
			ImGui::Text(T(TKEY("debug_player_wetness"), "Player wetness: %.2f"), it->second.wetness);
			ImGui::Text(T(TKEY("debug_player_wade"), "Waded wetness: %.2f up to %.0f units"), it->second.wadeWetness, it->second.waterline);
		}
	}
	ImGui::Checkbox(T(TKEY("debug_force_snow"), "Force Full Snow"), &debugForceSnow);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("debug_force_snow_tooltip"), "Draws every affected actor fully covered, whatever the weather. If nothing shows with this on, the problem is in the rendering, not in the weather rules. Not saved."));
	ImGui::Checkbox(T(TKEY("debug_force_wet"), "Force Soaked"), &debugForceWet);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("debug_force_wet_tooltip"), "Draws every affected actor soaked, whatever the weather. Needs Wetness Effects. Not saved."));
	if (Util::Button(T(TKEY("debug_clear"), "Clear All Snow and Wetness")))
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
	settings.WetnessStrength = Sanitize(settings.WetnessStrength, defaults.WetnessStrength, 0.0f, 1.0f);
	settings.SoakTime = Sanitize(settings.SoakTime, defaults.SoakTime, 5.0f, 600.0f);
	settings.IndoorDryTime = Sanitize(settings.IndoorDryTime, defaults.IndoorDryTime, 10.0f, 3600.0f);
	settings.FireDryTime = Sanitize(settings.FireDryTime, defaults.FireDryTime, 2.0f, 600.0f);
	settings.ClearSkyDryTime = Sanitize(settings.ClearSkyDryTime, defaults.ClearSkyDryTime, 10.0f, 3600.0f);
}

void ActorSnow::SaveSettings(json& o_json)
{
	o_json = settings;
}

void ActorSnow::RestoreDefaultSettings()
{
	settings = {};
}
