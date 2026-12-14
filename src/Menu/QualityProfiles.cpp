#include "Menu/QualityProfiles.h"

#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <string_view>

#include "CSEditor/SceneManager/SceneSettingsManager.h"
#include "Feature.h"
#include "Globals.h"
#include "I18n/I18n.h"
#include "Menu.h"
#include "Menu/MenuIcons.h"
#include "Profiler.h"
#include "State.h"
#include "Utils/UI.h"

namespace QualityProfiles
{
	namespace
	{
		/** What a setting mostly costs: the governor lowers the side that holds the frame rate. */
		enum class Cost
		{
			Cpu,
			Gpu,
			/** Reallocates targets or changes the render resolution: tiers only, the governor never moves it. */
			Structural
		};

		/** One setting and its value per tier, in Tier order. */
		struct Entry
		{
			std::string_view feature;  ///< Feature short name
			std::string_view pointer;  ///< JSON pointer inside the feature's settings
			std::array<nlohmann::json, static_cast<size_t>(Tier::Count)> values;
			Cost cost = Cost::Gpu;
		};

		const std::vector<Entry>& Entries()
		{
			// Standard is the code defaults (Upscaling's ratio aside, which has no fork default).
			static const std::vector<Entry> entries = {
				// Upscaler ratio: 1 Quality, 2 Balanced, 3 Performance. A CPU-bound frame leaves GPU room for more pixels.
				{ "Upscaling", "/qualityMode", { 3, 2, 1 }, Cost::Structural },

				// Sky occlusion redraws the occluders every capture: CPU draw calls
				{ "Skylighting", "/OcclusionMinRadius", { 96.0, 64.0, 32.0 }, Cost::Cpu },
				{ "Skylighting", "/OcclusionDistanceCulling", { 1.0, 0.5, 0.0 }, Cost::Cpu },
				{ "Skylighting", "/OcclusionUpdateInterval", { 66.0, 33.0, 33.0 }, Cost::Cpu },

				// Local light shadows: redraws are CPU draw calls, resolution and taps are GPU
				{ "LightLimitFix", "/LocalShadowSlots", { 8, 16, 24 }, Cost::Cpu },
				{ "LightLimitFix", "/LocalShadowResolution", { 1024, 0, 0 }, Cost::Structural },
				{ "LightLimitFix", "/LocalShadowSamples", { 4, 8, 8 } },
				{ "LightLimitFix", "/LocalShadowUpdatesPerFrame", { 2, 3, 4 }, Cost::Cpu },
				{ "LightLimitFix", "/LocalShadowRedrawBudgetMs", { 1.0, 1.5, 2.0 }, Cost::Cpu },
				{ "LightLimitFix", "/EnableContactShadows", { false, true, true } },
				{ "LightLimitFix", "/ContactShadowMaxSteps", { 4, 4, 8 } },

				// Global illumination: GPU, the interior voxel layer also memory
				{ "RadianceCascades", "/ExteriorResolution", { 1, 0, 0 }, Cost::Structural },
				{ "RadianceCascades", "/CascadeCount", { 5, 6, 6 }, Cost::Structural },
				{ "RadianceCascades", "/AOQuality", { 0, 2, 3 } },
				{ "RadianceCascades", "/StepCount", { 2, 2, 4 } },
				{ "RadianceCascades", "/InteriorLayer", { false, true, true }, Cost::Structural },
				{ "RadianceCascades", "/InteriorHalfRate", { true, false, false } },

				{ "VolumetricLighting", "/ExteriorQuality", { 0, 2, 2 } },
				{ "VolumetricLighting", "/InteriorQuality", { 1, 2, 2 } },

				// Volumetric clouds: GPU. Performance is the cloud Low preset; Ultra traces at full resolution.
				{ "PhysicalSky", "/rayMarchRange", { 5.0, 10.0, 16.0 } },
				{ "PhysicalSky", "/shadowVolumeRange", { 4.0, 8.0, 8.0 } },
				{ "PhysicalSky", "/marchStepScale", { 1.5, 1.062, 0.8 } },
				{ "PhysicalSky", "/cloudBlurRadius", { 0, 1, 1 } },
				{ "PhysicalSky", "/cloudHalfResTrace", { true, true, false }, Cost::Structural },
				{ "PhysicalSky", "/cloudCascadeShadows", { false, true, true } },

				{ "ScreenSpaceShadows", "/SampleCount", { 1, 2, 3 } },

				// Grass: thinning starts closer on Performance, full detail reaches further on Ultra
				{ "GrassOptimizations", "/FullDetailPixelSize", { 24.0, 16.0, 12.0 } },
				{ "GrassOptimizations", "/SimpleShadingPixelSize", { 10.0, 6.0, 4.0 } },
				{ "GrassCollision", "/TrackRagdolls", { false, true, true }, Cost::Cpu },

				{ "ParticleSim", "/MaxDistance", { 2500.0, 3500.0, 5000.0 } },
				{ "ParticleSim", "/IncludeNPCs", { false, true, true }, Cost::Cpu },
				{ "CapsuleShadows", "/MaxDistance", { 1024.0, 2048.0, 3072.0 } },
				{ "CausticLight", "/MaxDistance", { 2000.0, 3000.0, 4000.0 } },
				{ "CausticLight", "/MaxLightsPerPixel", { 6, 12, 12 } },
				{ "RealRain", "/ShellDensity", { 0.25, 0.5, 0.5 } },
				{ "RealRain", "/ShellQuality", { 1, 2, 2 } },
			};
			return entries;
		}

		/** @brief Loaded features the profiles cover, each once, in table order. */
		std::vector<Feature*> CoveredFeatures()
		{
			std::vector<Feature*> features;
			for (const auto& entry : Entries()) {
				auto* feature = Feature::FindFeatureByShortName(std::string(entry.feature));
				if (feature && feature->loaded && std::ranges::find(features, feature) == features.end())
					features.push_back(feature);
			}
			return features;
		}

		bool SameValue(const nlohmann::json& a_current, const nlohmann::json& a_wanted)
		{
			if (a_current.is_number() && a_wanted.is_number())
				return std::abs(a_current.get<double>() - a_wanted.get<double>()) <= 1e-3 * std::max(1.0, std::abs(a_wanted.get<double>()));
			return a_current == a_wanted;
		}

		const char* TierName(Tier a_tier)
		{
			switch (a_tier) {
			case Tier::Performance:
				return T("menu.quality_profiles.performance", "Performance");
			case Tier::Ultra:
				return T("menu.quality_profiles.ultra", "Ultra");
			default:
				return T("menu.quality_profiles.standard", "Standard");
			}
		}

		const char* TierTooltip(Tier a_tier)
		{
			switch (a_tier) {
			case Tier::Performance:
				return T("menu.quality_profiles.performance_tooltip", "Fewer sky occlusion and shadow redraws, quarter-resolution GI without the interior voxels, low clouds and shorter effect reach. For CPU-bound scenes and weaker GPUs.");
			case Tier::Ultra:
				return T("menu.quality_profiles.ultra_tooltip", "Upscaler Quality, full-resolution clouds, finest sky occlusion, more shadow slots and longer effect reach. Costs GPU time first.");
			default:
				return T("menu.quality_profiles.standard_tooltip", "The defaults: balanced for a CPU-bound game, spending the GPU headroom on Balanced upscaling, high AO and volumetric lighting.");
			}
		}
	}

	namespace
	{
		/** @brief Current value per entry, read through SaveSettings; null where the feature is not loaded or lacks it. */
		std::vector<nlohmann::json> ReadCurrentValues()
		{
			const auto& entries = Entries();
			std::vector<nlohmann::json> current(entries.size());
			for (auto* feature : CoveredFeatures()) {
				const auto shortName = feature->GetShortName();
				nlohmann::json values;
				{
					SceneSettingsManager::SceneLayerGuard sceneLayerGuard;
					feature->SaveSettings(values);
				}
				for (size_t i = 0; i < entries.size(); ++i) {
					const nlohmann::json::json_pointer pointer(std::string(entries[i].pointer));
					if (entries[i].feature == shortName && values.contains(pointer))
						current[i] = values.at(pointer);
				}
			}
			return current;
		}

		/**
		 * @brief Writes values into every covered loaded feature through its settings JSON.
		 * @param a_valueFor Value for an entry index, or null to leave that setting alone.
		 * @param a_userEdit Marks the features edited, like a change the user made in the menu.
		 */
		void Write(const std::function<const nlohmann::json*(size_t)>& a_valueFor, bool a_userEdit, std::string_view a_what)
		{
			const auto& entries = Entries();
			for (auto* feature : CoveredFeatures()) {
				const auto shortName = feature->GetShortName();
				SceneSettingsManager::SceneLayerGuard sceneLayerGuard;
				nlohmann::json values;
				feature->SaveSettings(values);
				bool changed = false;
				for (size_t i = 0; i < entries.size(); ++i) {
					if (entries[i].feature != shortName)
						continue;
					if (const auto* value = a_valueFor(i)) {
						const nlohmann::json::json_pointer pointer(std::string(entries[i].pointer));
						if (!values.contains(pointer) || !SameValue(values.at(pointer), *value)) {
							values[pointer] = *value;
							changed = true;
						}
					}
				}
				if (!changed)
					continue;
				try {
					feature->LoadSettings(values);
				} catch (const std::exception& e) {
					logger::warn("[QualityProfiles] {} rejected the {} values: {}", shortName, a_what, e.what());
					continue;
				}
				globals::state->CheckFeatureSettingsChanged(feature);
				globals::sceneSettingsManager->CaptureExternalFeatureChanges(feature, true);
				if (a_userEdit)
					globals::menu->MarkFeatureEdited(feature);
			}
		}
	}

	void Apply(Tier a_tier)
	{
		const auto index = static_cast<size_t>(a_tier);
		Write([&](size_t i) { return &Entries()[i].values[index]; }, true, TierName(a_tier));
		Governor::OnProfileApplied();
		logger::info("[QualityProfiles] Applied {}", TierName(a_tier));
	}

	std::optional<Tier> Detect()
	{
		std::array<bool, static_cast<size_t>(Tier::Count)> matches;
		matches.fill(true);
		for (auto* feature : CoveredFeatures()) {
			const auto shortName = feature->GetShortName();
			nlohmann::json values;
			{
				SceneSettingsManager::SceneLayerGuard sceneLayerGuard;
				feature->SaveSettings(values);
			}
			for (const auto& entry : Entries()) {
				if (entry.feature != shortName)
					continue;
				const nlohmann::json::json_pointer pointer(std::string(entry.pointer));
				const auto* current = values.contains(pointer) ? &values.at(pointer) : nullptr;
				for (size_t tier = 0; tier < matches.size(); ++tier)
					matches[tier] = matches[tier] && current && SameValue(*current, entry.values[tier]);
			}
		}
		for (size_t tier = 0; tier < matches.size(); ++tier) {
			if (matches[tier])
				return static_cast<Tier>(tier);
		}
		return std::nullopt;
	}

	void DrawCard()
	{
		Util::SectionCard card("##QualityProfiles", MenuIcons::kPerformance, T("menu.quality_profiles.title", "Quality Profile"));

		// Detect reads every covered feature's settings: once a second is enough for a label
		static std::optional<Tier> current;
		static double lastDetect = -1.0;
		const double now = ImGui::GetTime();
		if (lastDetect < 0.0 || now - lastDetect >= 1.0) {
			current = Detect();
			lastDetect = now;
		}

		ImGui::TextUnformatted(T("menu.quality_profiles.description", "Sets the settings that trade frame time for quality in one click. Other settings are left alone."));
		ImGui::TextDisabled(T("menu.quality_profiles.current", "Current: %s"), current ? TierName(*current) : T("menu.quality_profiles.custom", "Custom"));

		for (size_t i = 0; i < static_cast<size_t>(Tier::Count); ++i) {
			const auto tier = static_cast<Tier>(i);
			if (i)
				ImGui::SameLine();
			ImGui::PushID(static_cast<int>(i));
			if (Util::Button(TierName(tier))) {
				Apply(tier);
				lastDetect = -1.0;
			}
			Util::AddTooltip(TierTooltip(tier));
			ImGui::PopID();
		}
	}

	void DrawTable()
	{
		// Current values come from SaveSettings on every covered feature: refresh once a second, like Detect
		static std::vector<nlohmann::json> currentValues;
		static double lastRead = -1.0;
		const double now = ImGui::GetTime();
		const auto& entries = Entries();
		if (lastRead < 0.0 || now - lastRead >= 1.0 || currentValues.size() != entries.size()) {
			lastRead = now;
			currentValues = ReadCurrentValues();
		}

		const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
		if (!ImGui::BeginTable("##QualityProfilesTable", 6, flags))
			return;
		ImGui::TableSetupColumn(T("menu.quality_profiles.column_feature", "Feature"));
		ImGui::TableSetupColumn(T("menu.quality_profiles.column_setting", "Setting"));
		for (size_t tier = 0; tier < static_cast<size_t>(Tier::Count); ++tier)
			ImGui::TableSetupColumn(TierName(static_cast<Tier>(tier)));
		ImGui::TableSetupColumn(T("menu.quality_profiles.column_current", "Current"));
		ImGui::TableHeadersRow();

		for (size_t i = 0; i < entries.size(); ++i) {
			const auto& entry = entries[i];
			auto* feature = Feature::FindFeatureByShortName(std::string(entry.feature));
			if (!feature || !feature->loaded)
				continue;
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(feature->GetName().c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(entry.pointer.substr(1).data(), entry.pointer.data() + entry.pointer.size());
			bool matchesAny = false;
			for (size_t tier = 0; tier < static_cast<size_t>(Tier::Count); ++tier) {
				ImGui::TableNextColumn();
				const auto text = entry.values[tier].dump();
				const bool active = !currentValues[i].is_null() && SameValue(currentValues[i], entry.values[tier]);
				matchesAny = matchesAny || active;
				if (active)
					ImGui::TextColored(Util::Colors::GetSuccess(), "%s", text.c_str());
				else
					ImGui::TextDisabled("%s", text.c_str());
			}
			ImGui::TableNextColumn();
			const auto currentText = currentValues[i].is_null() ? std::string() : currentValues[i].dump();
			if (matchesAny)
				ImGui::TextUnformatted(currentText.c_str());
			else
				ImGui::TextColored(Util::Colors::GetWarning(), "%s", currentText.c_str());
		}
		ImGui::EndTable();
	}
	namespace Governor
	{
		namespace
		{
			using Clock = std::chrono::steady_clock;

			enum Side : size_t
			{
				kCpu,
				kGpu,
				kSides
			};

			/** Saved settings. Ceiling is the highest tier the governor may climb to. */
			struct Settings
			{
				bool Enabled = false;
				float TargetFps = 60.0f;
				int Ceiling = static_cast<int>(Tier::Ultra);
			};
			Settings settings;

			constexpr float kMinFps = 20.0f;
			constexpr float kMaxFps = 360.0f;
			/** Levels move in half tiers: numbers interpolate between two tiers, switches keep the cheaper tier. */
			constexpr float kStep = 0.5f;
			/** Frame average above the target by this share counts as a slow second. */
			constexpr float kSlowShare = 1.08f;
			/** Frame average below the target by this share counts as a second with headroom. */
			constexpr float kHeadroomShare = 0.85f;
			constexpr int kSlowSecondsToLower = 3;
			constexpr int kHeadroomSecondsToRaise = 12;
			/** The profiler's frame average spans 300 frames: wait for it to forget the old settings. */
			constexpr auto kSettle = std::chrono::seconds(8);
			/** A raise followed by a lower on the same side this soon did not fit: that side stays down for a while. */
			constexpr auto kFailedRaiseWindow = std::chrono::seconds(30);
			constexpr auto kRaiseBlock = std::chrono::seconds(180);
			// Mirrors ProfilingRenderer::ClassifyBound: the share of the frame the render thread waits in Present and Reflex
			constexpr float kCpuBoundWaitShare = 0.1f;
			constexpr float kGpuBoundWaitShare = 0.25f;

			enum class Action
			{
				None,
				Lowered,
				Raised
			};

			struct RunState
			{
				bool running = false;
				std::array<float, kSides> levels{ 1.0f, 1.0f };
				/** Value per entry before the governor first wrote; restored when it is turned off. */
				std::vector<nlohmann::json> baseline;
				Clock::time_point lastEval{};
				Clock::time_point settleUntil{};
				Clock::time_point lastRaise{};
				size_t lastRaiseSide = kSides;
				std::array<Clock::time_point, kSides> raiseBlockedUntil{};
				int slowSeconds = 0;
				int headroomSeconds = 0;
				float frameMs = 0.0f;
				float waitShare = 0.0f;
				Action lastAction = Action::None;
				size_t lastSide = kSides;
			};
			RunState run;

			size_t SideOf(Cost a_cost) { return a_cost == Cost::Cpu ? kCpu : kGpu; }

			float Ceiling() { return static_cast<float>(std::clamp(settings.Ceiling, 0, static_cast<int>(Tier::Count) - 1)); }

			/** @brief The entry's value at a level between two tiers. */
			nlohmann::json ValueAt(const Entry& a_entry, float a_level)
			{
				constexpr int last = static_cast<int>(Tier::Count) - 1;
				const int lo = std::clamp(static_cast<int>(std::floor(a_level)), 0, last);
				const int hi = std::min(lo + 1, last);
				const float t = std::clamp(a_level - static_cast<float>(lo), 0.0f, 1.0f);
				const auto& a = a_entry.values[lo];
				const auto& b = a_entry.values[hi];
				if (t <= 0.0f || !a.is_number() || !b.is_number())
					return a;
				const double value = a.get<double>() + (b.get<double>() - a.get<double>()) * t;
				if (a.is_number_integer() && b.is_number_integer())
					return static_cast<int64_t>(std::llround(value));
				return value;
			}

			void WriteLevels()
			{
				const auto& entries = Entries();
				std::vector<nlohmann::json> values(entries.size());
				for (size_t i = 0; i < entries.size(); ++i) {
					if (entries[i].cost != Cost::Structural)
						values[i] = ValueAt(entries[i], run.levels[SideOf(entries[i].cost)]);
				}
				Write([&](size_t i) { return values[i].is_null() ? nullptr : &values[i]; }, false, "governor");
			}

			void Start(Clock::time_point a_now)
			{
				run = {};
				run.baseline = ReadCurrentValues();
				const auto tier = Detect();
				const float start = std::min(static_cast<float>(tier.value_or(Tier::Standard)), Ceiling());
				run.levels = { start, start };
				run.running = true;
				run.lastEval = a_now;
				run.settleUntil = a_now + kSettle;
				WriteLevels();
				logger::info("[QualityGovernor] Started at level {:.1f}, target {:.0f} FPS", start, settings.TargetFps);
			}

			void Stop()
			{
				if (run.running && !run.baseline.empty()) {
					const auto& entries = Entries();
					Write([&](size_t i) { return entries[i].cost == Cost::Structural || run.baseline[i].is_null() ? nullptr : &run.baseline[i]; }, false, "governor restore");
					logger::info("[QualityGovernor] Stopped, settings restored");
				}
				run = {};
			}

			void Move(size_t a_side, float a_delta, Clock::time_point a_now)
			{
				run.levels[a_side] = std::clamp(run.levels[a_side] + a_delta, 0.0f, Ceiling());
				run.lastAction = a_delta < 0.0f ? Action::Lowered : Action::Raised;
				run.lastSide = a_side;
				if (a_delta > 0.0f) {
					run.lastRaise = a_now;
					run.lastRaiseSide = a_side;
				}
				run.settleUntil = a_now + kSettle;
				run.slowSeconds = 0;
				run.headroomSeconds = 0;
				WriteLevels();
				logger::info("[QualityGovernor] {} {} level to {:.1f} (frame {:.1f} ms, wait {:.0f}%)", a_delta < 0.0f ? "Lowered" : "Raised",
					a_side == kCpu ? "CPU" : "GPU", run.levels[a_side], run.frameMs, run.waitShare * 100.0f);
			}

			/** @brief The side to lower when the frame is slow, or kSides when lowering would not help. */
			size_t SideToLower(bool a_cpuBound, bool a_gpuBound)
			{
				const auto& l = run.levels;
				if (a_cpuBound)
					return l[kCpu] > 0.0f ? kCpu : kSides;  // GPU settings cost a CPU-bound frame nothing
				if (a_gpuBound)
					return l[kGpu] > 0.0f ? kGpu : (l[kCpu] > 0.0f ? kCpu : kSides);
				const size_t first = l[kGpu] >= l[kCpu] ? kGpu : kCpu;
				const size_t second = first == kGpu ? kCpu : kGpu;
				return l[first] > 0.0f ? first : (l[second] > 0.0f ? second : kSides);
			}
		}

		void Tick()
		{
			if (!settings.Enabled) {
				if (run.running)
					Stop();
				return;
			}
			const auto now = Clock::now();
			if (now - run.lastEval < std::chrono::seconds(1))
				return;
			run.lastEval = now;

			// Paused, loading or in a menu, the frame time says nothing about the settings
			auto* ui = globals::game::ui;
			const auto* state = globals::state;
			if (!ui || ui->GameIsPaused() || state->isMainMenuOpen || state->isLoadingMenuOpen || globals::menu->IsOpen()) {
				run.slowSeconds = 0;
				run.headroomSeconds = 0;
				run.settleUntil = now + kSettle;
				return;
			}
			if (!run.running) {
				Start(now);
				return;
			}

			// The ceiling may have dropped under the current levels
			for (size_t side = 0; side < kSides; ++side) {
				if (run.levels[side] > Ceiling()) {
					Move(side, Ceiling() - run.levels[side], now);
					return;
				}
			}
			if (now < run.settleUntil)
				return;

			const auto frame = globals::profiler->GetFrameStats();
			const auto wait = globals::profiler->GetWaitStats();
			if (frame.count < 60 || frame.avgMs <= 0.0f)
				return;
			run.frameMs = frame.avgMs;
			run.waitShare = std::clamp(wait.avgMs / frame.avgMs, 0.0f, 1.0f);
			const float targetMs = 1000.0f / std::clamp(settings.TargetFps, kMinFps, kMaxFps);
			if (run.frameMs > targetMs * kSlowShare) {
				run.slowSeconds++;
				run.headroomSeconds = 0;
			} else if (run.frameMs < targetMs * kHeadroomShare) {
				run.headroomSeconds++;
				run.slowSeconds = 0;
			} else {
				run.slowSeconds = 0;
				run.headroomSeconds = 0;
			}

			const bool cpuBound = run.waitShare < kCpuBoundWaitShare;
			const bool gpuBound = run.waitShare > kGpuBoundWaitShare;
			if (run.slowSeconds >= kSlowSecondsToLower) {
				const size_t side = SideToLower(cpuBound, gpuBound);
				run.slowSeconds = 0;
				if (side == kSides)
					return;
				if (run.lastRaiseSide == side && now - run.lastRaise < kFailedRaiseWindow)
					run.raiseBlockedUntil[side] = now + kRaiseBlock;
				Move(side, -kStep, now);
			} else if (run.headroomSeconds >= kHeadroomSecondsToRaise) {
				run.headroomSeconds = 0;
				// Spend the headroom on the side that is not holding the frame first
				const std::array<size_t, kSides> order = cpuBound ? std::array<size_t, kSides>{ kGpu, kCpu } : std::array<size_t, kSides>{ kCpu, kGpu };
				for (const size_t side : order) {
					if (run.levels[side] + kStep <= Ceiling() + 1e-3f && now >= run.raiseBlockedUntil[side]) {
						Move(side, kStep, now);
						break;
					}
				}
			}
		}

		void OnProfileApplied()
		{
			// The new tier becomes the baseline; the next tick starts again from it
			run = {};
		}

		void Load(const nlohmann::json& a_json)
		{
			Settings loaded;
			if (a_json.is_object()) {
				if (auto it = a_json.find("Enabled"); it != a_json.end() && it->is_boolean())
					loaded.Enabled = it->get<bool>();
				if (auto it = a_json.find("TargetFps"); it != a_json.end() && it->is_number()) {
					const float fps = it->get<float>();
					loaded.TargetFps = std::isfinite(fps) ? std::clamp(fps, kMinFps, kMaxFps) : loaded.TargetFps;
				}
				if (auto it = a_json.find("Ceiling"); it != a_json.end() && it->is_number_integer())
					loaded.Ceiling = std::clamp(it->get<int>(), 0, static_cast<int>(Tier::Count) - 1);
			}
			settings = loaded;
			// The feature settings were reloaded with these: nothing of the governor's is left to restore
			run = {};
		}

		void Save(nlohmann::json& o_json)
		{
			o_json = nlohmann::json{
				{ "Enabled", settings.Enabled },
				{ "TargetFps", settings.TargetFps },
				{ "Ceiling", settings.Ceiling },
			};
		}

		void DrawCard()
		{
			Util::SectionCard card("##QualityGovernor", MenuIcons::kPerformance, T("menu.quality_governor.title", "Performance Governor"));
			ImGui::TextWrapped("%s", T("menu.quality_governor.description", "Holds a target frame rate by moving the profile settings between the tiers, half a tier at a time. It lowers the CPU settings when the CPU holds the frame and the GPU settings when the GPU does, and climbs back when there is headroom."));

			bool changed = ImGui::Checkbox(T("menu.quality_governor.enabled", "Enable governor"), &settings.Enabled);
			Util::AddTooltip(T("menu.quality_governor.enabled_tooltip", "Turning it off puts back the values it found. It never changes the upscaler ratio or settings that reallocate render targets. Saving while it runs saves its current values."));
			changed |= ImGui::SliderFloat(T("menu.quality_governor.target", "Target FPS"), &settings.TargetFps, kMinFps, 240.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
			Util::AddTooltip(T("menu.quality_governor.target_tooltip", "Keep it at or below your frame limiter or VSync rate: above it the frame can never reach the target and the governor walks everything down."));

			const char* tiers[] = { T("menu.quality_profiles.performance", "Performance"), T("menu.quality_profiles.standard", "Standard"), T("menu.quality_profiles.ultra", "Ultra") };
			changed |= ImGui::Combo(T("menu.quality_governor.ceiling", "Highest tier"), &settings.Ceiling, tiers, static_cast<int>(Tier::Count));
			Util::AddTooltip(T("menu.quality_governor.ceiling_tooltip", "The governor never climbs above this tier."));
			if (changed)
				globals::state->CheckCoreSettingsChanged();

			if (!settings.Enabled)
				return;
			if (!run.running) {
				ImGui::TextDisabled("%s", T("menu.quality_governor.waiting", "Starts once the game runs with the menu closed."));
				return;
			}
			ImGui::TextDisabled(T("menu.quality_governor.levels", "CPU level %.1f, GPU level %.1f (0 Performance, 1 Standard, 2 Ultra)"), run.levels[kCpu], run.levels[kGpu]);
			if (run.frameMs > 0.0f)
				ImGui::TextDisabled(T("menu.quality_governor.frame", "Last reading: frame %.1f ms, waiting on the GPU or a limiter %.0f%%"), run.frameMs, run.waitShare * 100.0f);
			if (run.lastAction != Action::None) {
				const char* side = run.lastSide == kCpu ? T("menu.quality_governor.side_cpu", "CPU") : T("menu.quality_governor.side_gpu", "GPU");
				if (run.lastAction == Action::Lowered)
					ImGui::TextDisabled(T("menu.quality_governor.lowered", "Last change: lowered the %s settings"), side);
				else
					ImGui::TextDisabled(T("menu.quality_governor.raised", "Last change: raised the %s settings"), side);
			}
		}
	}
}
