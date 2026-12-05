#pragma once

#include <cstdint>
#include <string>

/**
 * @brief Actor Snow: snow settles on characters and creatures out in a snowfall and melts away indoors,
 * near fires, in rain and in water. Rain and swimming also soak them, and they dry off indoors, by a
 * fire or under a clear sky.
 *
 * Each actor carries a snow amount and a wetness integrated on the CPU from the weather and its
 * surroundings. The per-draw values travel in the fork's PerShader cbuffer (b4, ActorSnow and
 * ActorWetness), so a draw that is not an actor only clears eight floats. The Lighting shader lays a
 * procedural snow layer on up-facing parts of armour, clothes, hair and creature bodies (bare skin is
 * left alone because snow melts on it), and feeds the wetness into Wetness Effects' surface state, so a
 * wet actor keeps its darker, glossier look after leaving the rain, where the outdoor rain wetness and
 * its sky occlusion no longer reach.
 */
struct ActorSnow : Feature
{
	virtual inline std::string GetName() override { return "Actor Snow"; }
	virtual std::string GetDisplayName() override { return T("feature.actor_snow.name", "Actor Snow"); }
	virtual inline std::string GetShortName() override { return "ActorSnow"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kSkyAndWeather; }
	virtual inline std::string_view GetShaderDefineName() override { return "ACTOR_SNOW"; }
	virtual inline bool HasShaderDefine(RE::BSShader::Type a_type) override { return a_type == RE::BSShader::Type::Lighting; }

	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return {
			T("feature.actor_snow.description", "Snow builds up on characters and creatures caught in a snowfall, and melts once they are indoors, by a fire, in the rain or in water."),
			{ T("feature.actor_snow.key_feature_1", "Settles first on shoulders, hoods, hair and backs, then spreads"),
				T("feature.actor_snow.key_feature_2", "Melts indoors and near fires, turning to slush on the way"),
				T("feature.actor_snow.key_feature_3", "Rain melts it and water washes it off"),
				T("feature.actor_snow.key_feature_4", "Bare skin stays clear"),
				T("feature.actor_snow.key_feature_5", "Rain and swimming soak characters, who dry off indoors, by a fire or in the sun (needs Wetness Effects)") }
		};
	}

	/** @brief Persisted user settings. */
	struct Settings
	{
		bool Enabled = true;
		bool AffectPlayer = true;
		bool AffectNPCs = true;
		bool AffectCreatures = true;
		/** @brief Outdoors where Snow Cover lays snow on the ground, characters keep a light dusting between snowfalls. */
		bool SnowyGroundDusting = true;
		/** @brief Coverage reached at full accumulation, 0 to 1. */
		float Strength = 1.0f;
		/** @brief Seconds of snowfall to reach full accumulation. */
		float AccumulationTime = 120.0f;
		/** @brief Seconds to melt completely indoors. */
		float IndoorMeltTime = 90.0f;
		/** @brief Seconds to melt completely next to a fire. */
		float FireMeltTime = 12.0f;
		/** @brief Seconds to melt completely in the rain. */
		float RainMeltTime = 60.0f;
		/** @brief Seconds to melt completely outdoors once the snowfall stops. */
		float ClearSkyMeltTime = 900.0f;
		/** @brief Actors carry their own wetness from rain and water. Drawn through Wetness Effects. */
		bool Wetness = true;
		/** @brief Gloss and darkening of a fully soaked actor, 0 to 1. */
		float WetnessStrength = 0.8f;
		/** @brief Seconds of heavy rain to soak an actor through. */
		float SoakTime = 45.0f;
		/** @brief Seconds to dry completely indoors. */
		float IndoorDryTime = 240.0f;
		/** @brief Seconds to dry completely next to a fire. */
		float FireDryTime = 25.0f;
		/** @brief Seconds to dry completely outdoors once the rain stops. */
		float ClearSkyDryTime = 420.0f;
	};

	Settings settings;

	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;
	virtual void PostPostLoad() override;
	/** @brief Forgets every actor's snow: it belongs to the session being left. */
	virtual void GameReset() override;
	/** @brief Starts the loaded save with clean actors. */
	virtual void GameLoaded() override { GameReset(); }

	/**
	 * @brief Writes the snow and wetness of the actor drawn by this pass into PerShader.ActorSnow and
	 * PerShader.ActorWetness, or zero.
	 * @param a_pass The Lighting pass about to be set up.
	 */
	void UpdatePermutation(RE::BSRenderPass* a_pass);

private:
	/** @brief Which rule set an actor's snow rate on its last update, shown in the Debug section. */
	enum class Condition : std::uint8_t
	{
		NotAffected,
		Swimming,
		Interior,
		NearFire,
		Snowfall,
		Rain,
		Clear,
	};

	struct ActorState
	{
		float amount = 0.0f;
		float wetness = 0.0f;
		/** Height above the feet of the deepest water waded through since the legs were last dry. */
		float waterline = 0.0f;
		/** Wetness below the waterline, 0..1; soaks while wading and dries like the whole-body wetness. */
		float wadeWetness = 0.0f;
		float slush = 0.0f;
		float ground = 0.0f;
		double lastClock = 0.0;
		float seed = 0.0f;
		std::uint32_t frame = UINT32_MAX;
		bool isNPC = false;
		Condition condition = Condition::Clear;
		float4 output{ 0.0f, 0.0f, 0.0f, 0.0f };
		float4 wetOutput{ 0.0f, 0.0f, 0.0f, 0.0f };
	};

	ankerl::unordered_dense::map<RE::FormID, ActorState> actors;

	// Scene state, refreshed on the first actor draw of each frame.
	std::uint32_t sceneFrame = UINT32_MAX;
	// Seconds since the session started. Double: a float stops advancing by a frame's delta after a long session.
	double clock = 0.0;
	float lastHoursPassed = -1.0f;
	float snowfall = 0.0f;
	float rainfall = 0.0f;
	bool snowyGround = false;
	// Debug only, not saved: every actor drawn fully covered, to tell a rendering fault from the weather rules.
	bool debugForceSnow = false;
	// Debug only, not saved: every actor drawn soaked.
	bool debugForceWet = false;
	std::uint32_t snowyActors = 0;
	std::uint32_t snowyActorsFrame = UINT32_MAX;

	void UpdateScene();
	/** @brief Snow Cover's ground snow at the actor, 0 to 1; 0 where Snow Cover has no snow map. */
	float GetGroundSnow(RE::Actor* a_actor) const;
	/** @brief Depth of the water the actor stands in, clamped to a_maxDepth; 0 out of any water volume. */
	static float GetWadeDepth(RE::Actor* a_actor, float a_maxDepth);
	/** @brief Integrates the actor's snow and wetness for this frame; both outputs land in its ActorState. */
	const ActorState& UpdateActor(RE::Actor* a_actor);
	bool IsNearFire(const RE::NiPoint3& a_position) const;
};
