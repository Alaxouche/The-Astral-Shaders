#include "GpuDrivenStatics.h"

#include "../I18n/I18n.h"
#include "Globals.h"
#include "State.h"
#include "Utils/DebugSection.h"
#include "Utils/UI.h"

namespace
{
	double PerFrame(uint64_t a_value, uint32_t a_frames)
	{
		return a_frames ? static_cast<double>(a_value) / static_cast<double>(a_frames) : 0.0;
	}

	double Share(uint64_t a_part, uint64_t a_whole)
	{
		return a_whole ? 100.0 * static_cast<double>(a_part) / static_cast<double>(a_whole) : 0.0;
	}

	const char* Text(const RE::BSFixedString& a_string)
	{
		const char* text = a_string.c_str();
		return text ? text : "";
	}

	int64_t Now()
	{
		LARGE_INTEGER counter;
		QueryPerformanceCounter(&counter);
		return counter.QuadPart;
	}
}

void GpuDrivenStatics::CheckFrame()
{
	const uint32_t frame = globals::state->frameCount;
	if (frame == countedFrame)
		return;
	if (countedFrame != UINT32_MAX)
		FinishFrame();
	countedFrame = frame;
	previousSetupTicks = 0;
}

void GpuDrivenStatics::OnLightingSetupGeometry(const RE::BSRenderPass* a_pass)
{
	if (!counting || !a_pass)
		return;

	const int64_t now = Now();
	if (pending) {
		totals.unflushed++;
		Commit();
	}
	CheckFrame();
	if (!counting)
		return;

	totals.lightingDraws++;
	if (previousSetupTicks) {
		const int64_t gap = now - previousSetupTicks;
		if (gap > 0 && static_cast<double>(gap) * 1e6 < kMaxDrawGapUs * static_cast<double>(ticksPerSecond)) {
			totals.costTicks += static_cast<uint64_t>(gap);
			totals.costSamples++;
		}
	}
	previousSetupTicks = now;

	auto* geometry = a_pass->geometry;
	if (!geometry || geometry->GetType().get() != RE::BSGeometry::Type::kTriShape)
		return;
	const auto& geometryData = geometry->GetGeometryRuntimeData();
	if (geometryData.skinInstance || !geometryData.rendererData)
		return;

	BatchKey key{};
	key.mesh = geometryData.rendererData;
	key.technique = a_pass->passEnum;
	if (auto* property = a_pass->shaderProperty) {
		key.flags = property->flags.underlying();
		if (auto* material = static_cast<RE::BSLightingShaderMaterialBase*>(property->material)) {
			key.material = material;
			key.diffuse = material->diffuseTexture.get();
			key.normal = material->normalTexture.get();
		}
	}
	const auto& shadowState = globals::game::shadowState->GetRuntimeData();
	key.colorTarget = static_cast<uint32_t>(shadowState.renderTargets[0]);
	key.depthTarget = shadowState.depthStencil;

	pendingKey = key;
	pendingGeometry = geometry;
	pending = true;
}

void GpuDrivenStatics::OnDrawStateFlush()
{
	if (!pending)
		return;
	Commit();
}

void GpuDrivenStatics::Commit()
{
	pending = false;
	auto& key = pendingKey;

	// The state the draw is submitted with: the pixel shader variant Community Shaders bound in
	// UpdateLightingVariant and the permutation data State::Draw uploaded.
	const auto* state = globals::state;
	const auto& variant = state->lightingVariant;
	key.pixelShader = variant.bound ? variant.bound : variant.full;
	key.permutation = ankerl::unordered_dense::detail::wyhash::hash(&state->permutationData, sizeof(state->permutationData));

	if (variant.detail && variant.bound == variant.detail)
		totals.detailMapDraws++;
	if (state->permutationData.ExtraShaderDescriptor & static_cast<uint32_t>(State::ExtraShaderDescriptors::TreeBend))
		totals.treeBendDraws++;
	if (state->permutationData.LivingWindowBound.w != 0.0f)
		totals.livingWindowDraws++;

	totals.staticDraws++;
	frameStaticDraws++;
	auto& target = targets[key.colorTarget];
	target.staticDraws++;

	for (uint32_t level = 0; level < kStrict; ++level) {
		const uint64_t hash = ankerl::unordered_dense::detail::wyhash::hash(&key, kLevelBytes[level]);
		if (!frameLevelKeys[level].insert(hash).second)
			totals.repeats[level]++;
	}

	{
		BatchKey anyTechnique = key;
		anyTechnique.technique = 0;
		if (!frameAnyTechniqueKeys.insert(BatchKeyHash{}(anyTechnique)).second)
			totals.anyTechniqueRepeats++;
	}

	if (hasPreviousKey && key == previousKey)
		totals.consecutive++;
	previousKey = key;
	hasPreviousKey = true;

	auto [frameEntry, newThisFrame] = frameKeys.try_emplace(key, 0u);
	frameEntry->second++;
	if (!newThisFrame) {
		totals.repeats[kStrict]++;
		target.strictRepeats++;
		return;
	}

	// Names are copied while the geometry is known to be alive: the group outlives it.
	auto [group, newGroup] = windowGroups.try_emplace(key);
	if (newGroup) {
		if (pendingGeometry)
			group->second.shape = pendingGeometry->name;
		if (key.diffuse)
			group->second.texture = static_cast<const RE::NiSourceTexture*>(key.diffuse)->name;
		group->second.technique = key.technique;
	}
}

void GpuDrivenStatics::StartCounting()
{
	LARGE_INTEGER frequency;
	QueryPerformanceFrequency(&frequency);
	ticksPerSecond = frequency.QuadPart;

	totals = {};
	for (auto& keys : frameLevelKeys)
		keys.clear();
	frameAnyTechniqueKeys.clear();
	frameKeys.clear();
	windowGroups.clear();
	targets.clear();
	topGroups.clear();
	frameStaticDraws = 0;
	pending = false;
	pendingGeometry = nullptr;
	hasPreviousKey = false;
	previousSetupTicks = 0;
	countedFrame = UINT32_MAX;
	counting = true;
}

void GpuDrivenStatics::FinishFrame()
{
	totals.frames++;
	totals.maxStaticDraws = std::max(totals.maxStaticDraws, frameStaticDraws);
	totals.groups += frameKeys.size();
	for (const auto& [key, count] : frameKeys) {
		if (count >= 4) {
			totals.drawsInGroups4 += count;
			totals.instancedDraws4++;
		}
		if (count >= 16)
			totals.drawsInGroups16 += count;
		if (auto group = windowGroups.find(key); group != windowGroups.end()) {
			group->second.draws += count;
			if (count >= 2)
				group->second.frames++;
		}
	}
	for (auto& keys : frameLevelKeys)
		keys.clear();
	frameAnyTechniqueKeys.clear();
	frameKeys.clear();
	frameStaticDraws = 0;
	hasPreviousKey = false;

	if (totals.frames >= kWindowFrames) {
		counting = false;
		BuildTopGroups();
	}
}

void GpuDrivenStatics::BuildTopGroups()
{
	topGroups.clear();
	topGroups.reserve(windowGroups.size());
	for (const auto& [key, group] : windowGroups)
		topGroups.push_back(&group);
	const size_t shown = std::min(kTopGroups, topGroups.size());
	std::partial_sort(topGroups.begin(), topGroups.begin() + shown, topGroups.end(),
		[](const Group* a, const Group* b) { return a->draws > b->draws; });
	topGroups.resize(shown);
}

#define I18N_KEY_PREFIX "feature.gpu_driven_statics."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(GpuDrivenStatics::Settings, Instancing, DepthPrepass, SunShadows, MinInstances)

void GpuDrivenStatics::LoadSettings(json& o_json)
{
	settings = o_json;
	settings.MinInstances = std::clamp(settings.MinInstances, 2u, 64u);
}

void GpuDrivenStatics::SaveSettings(json& o_json)
{
	o_json = settings;
}

void GpuDrivenStatics::RestoreDefaultSettings()
{
	settings = {};
}

void GpuDrivenStatics::DrawSettings()
{
	{
		Util::DisableGuard disable(!hooksInstalled);
		ImGui::Checkbox(T(TKEY("instancing"), "Instanced Statics"), &settings.Instancing);
	}
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("instancing_tooltip"), "Draws repeated static meshes of the main world pass (rocks, fences, clutter, plants) in one instanced draw per mesh, which removes most of their CPU draw cost. Objects still fading in, trees, actors, transparent and LOD objects are drawn as before."));
	{
		Util::DisableGuard disable(!hooksInstalled || !settings.Instancing);
		ImGui::Checkbox(T(TKEY("depth_prepass"), "Instanced Depth Prepass"), &settings.DepthPrepass);
	}
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("depth_prepass_tooltip"), "Also draws repeated static meshes of the engine's depth prepass instanced. Depth-only copies of a mesh need no lights or normal map, so far more of them share one draw. Every instance gets the exact transform the engine would upload, checked bit for bit on each group."));
	{
		Util::DisableGuard disable(!hooksInstalled || !settings.Instancing);
		ImGui::Checkbox(T(TKEY("sun_shadows"), "Instanced Sun Shadows"), &settings.SunShadows);
	}
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("sun_shadows_tooltip"), "Also draws repeated static casters of the sun shadow cascades instanced. The far cascade holds the most draws of the frame. Each group's transform is checked bit for bit against the engine's; a mismatch draws that group as before."));
	int minInstances = static_cast<int>(settings.MinInstances);
	if (ImGui::SliderInt(T(TKEY("min_instances"), "Smallest Group"), &minInstances, 2, 16))
		settings.MinInstances = static_cast<uint32_t>(minInstances);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("min_instances_tooltip"), "Fewest copies of a mesh drawn together as one instanced draw. Smaller groups are drawn one by one."));
	if (!hooksInstalled)
		ImGui::TextDisabled("%s", T(TKEY("hooks_missing"), "The draw hooks are not installed: instancing is unavailable."));
}

void GpuDrivenStatics::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;

	ImGui::SeparatorText(T(TKEY("instancing_stats"), "Instancing, last frame"));
	ImGui::Text(T(TKEY("stats_deferred"), "Passes held back: %u"), lastFrameStats.deferred);
	ImGui::Text(T(TKEY("stats_solo"), "Passes drawn at once, too few copies last frame: %u"), lastFrameStats.solo);
	ImGui::Text(T(TKEY("stats_groups"), "Instanced draws: %u covering %u passes (%u draws saved)"), lastFrameStats.groups, lastFrameStats.instanced,
		lastFrameStats.instanced - lastFrameStats.groups);
	ImGui::Text(T(TKEY("stats_prepass"), "Of those, depth prepass: %u instanced draws covering %u passes"), lastFrameStats.prepassGroups, lastFrameStats.prepassInstanced);
	ImGui::Text(T(TKEY("stats_sun_shadows"), "Of those, sun shadow cascades: %u instanced draws covering %u passes"), lastFrameStats.shadowGroups, lastFrameStats.shadowInstanced);
	ImGui::Text(T(TKEY("stats_fallback"), "Passes drawn one by one in groups that could not be instanced: %u"), lastFrameStats.fallback);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("stats_fallback_tooltip"), "Their instanced vertex shader is still compiling, the draw carried per-draw feature data (Tree Wind, Living Windows, Detail Maps), or the engine drew the first copy as moving, whose motion the other copies cannot share."));
	{
		uint32_t ready = 0, compiling = 0, failed = 0;
		for (const auto& [descriptor, entry] : instancedShaders) {
			if (entry->ready.load(std::memory_order_acquire))
				ready++;
			else if (entry->failed.load(std::memory_order_acquire))
				failed++;
			else
				compiling++;
		}
		ImGui::Text(T(TKEY("stats_shaders"), "Instanced vertex shaders: %u ready, %u compiling, %u failed"), ready, compiling, failed);
	}
	ImGui::Text(T(TKEY("stats_rejected"), "Meshes left out for per-draw feature data: %u"), static_cast<uint32_t>(rejectedKeys.size()));
	ImGui::Text(T(TKEY("stats_transform_check"), "Instance transforms checked against the engine: %llu, differing: %llu"), transformChecks, transformMismatches);
	if (auto _tt = Util::HoverTooltipWrapper()) {
		ImGui::Text("%s", T(TKEY("stats_transform_check_tooltip"), "Each instanced group's first pass is compared bit for bit with the World the engine uploads. Any difference makes instances z-fight; the first ones are written to the log."));
	}

	ImGui::SeparatorText(T(TKEY("measure"), "Measurement"));
	section.Hint(T(TKEY("debug_hint"), "Counts the Lighting draws of static meshes over a window of frames, grouped by what one instanced draw would have to share."));

	if (counting) {
		ImGui::Text(T(TKEY("counting"), "Counting: frame %u of %u"), totals.frames, kWindowFrames);
		if (Util::Button(T(TKEY("stop"), "Stop"))) {
			counting = false;
			pending = false;
			BuildTopGroups();
		}
	} else if (Util::Button(T(TKEY("count"), "Count"))) {
		StartCounting();
	}
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("count_tooltip"), "Counts for 600 frames (about 10 s at 60 fps), then stops by itself. Keep the camera still. The count adds a few hash lookups per draw while it runs."));

	const uint32_t frames = totals.frames;
	if (frames == 0) {
		ImGui::TextDisabled("%s", T(TKEY("no_data"), "No complete frame counted yet."));
		return;
	}
	const uint64_t staticDraws = totals.staticDraws;

	ImGui::SeparatorText(T(TKEY("per_frame"), "Per frame"));
	ImGui::Text(T(TKEY("lighting_draws"), "Lighting draws: %.0f"), PerFrame(totals.lightingDraws, frames));
	ImGui::Text(T(TKEY("static_draws"), "Static mesh draws: %.0f (%.1f %% of Lighting draws, at most %u)"),
		PerFrame(staticDraws, frames), Share(staticDraws, totals.lightingDraws), totals.maxStaticDraws);

	ImGui::SeparatorText(T(TKEY("repeats"), "Draws that repeat a key already drawn in the frame"));
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("repeats_tooltip"), "Each line adds what one instanced draw must also share. The drop from one line to the next is what that part splits."));
	const char* levelNames[kLevelCount] = {
		T(TKEY("level_mesh"), "Same mesh"),
		T(TKEY("level_pass"), "+ technique, textures, flags, render target"),
		T(TKEY("level_material"), "+ material"),
		T(TKEY("level_pixel_shader"), "+ pixel shader variant"),
		T(TKEY("level_strict"), "+ per-draw feature data (strict)"),
	};
	for (uint32_t level = 0; level < kLevelCount; ++level)
		ImGui::Text("%s: %.0f (%.1f %%)", levelNames[level], PerFrame(totals.repeats[level], frames), Share(totals.repeats[level], staticDraws));  // i18n-ignore: labels translated above
	ImGui::Text(T(TKEY("any_technique"), "Strict without the technique: %.0f (%.1f %%)"), PerFrame(totals.anyTechniqueRepeats, frames), Share(totals.anyTechniqueRepeats, staticDraws));
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("any_technique_tooltip"), "The technique carries the engine's per-geometry light count, which the Lighting shader ignores under Light Limit Fix. The compiled shader descriptors stay in the key."));

	ImGui::SeparatorText(T(TKEY("strict_groups"), "Strict keys"));
	ImGui::Text(T(TKEY("consecutive"), "Same key as the static draw before: %.0f (%.1f %%)"), PerFrame(totals.consecutive, frames), Share(totals.consecutive, staticDraws));
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("consecutive_tooltip"), "These could be merged without changing the engine's draw order."));
	ImGui::Text(T(TKEY("groups"), "Distinct keys: %.0f"), PerFrame(totals.groups, frames));
	ImGui::Text(T(TKEY("groups_4"), "Draws in keys drawn 4 times or more: %.0f (%.1f %%), would become %.0f draws"),
		PerFrame(totals.drawsInGroups4, frames), Share(totals.drawsInGroups4, staticDraws), PerFrame(totals.instancedDraws4, frames));
	ImGui::Text(T(TKEY("groups_16"), "Draws in keys drawn 16 times or more: %.0f (%.1f %%)"), PerFrame(totals.drawsInGroups16, frames), Share(totals.drawsInGroups16, staticDraws));

	ImGui::SeparatorText(T(TKEY("cost"), "Main thread cost"));
	const double usPerDraw = totals.costSamples && ticksPerSecond ?
	                             static_cast<double>(totals.costTicks) * 1e6 / static_cast<double>(totals.costSamples) / static_cast<double>(ticksPerSecond) :
	                             0.0;
	ImGui::Text(T(TKEY("cost_per_draw"), "Per Lighting draw: %.2f us (%.0f %% of draws timed)"), usPerDraw, Share(totals.costSamples, totals.lightingDraws));
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("cost_per_draw_tooltip"), "Time between two consecutive Lighting draws, gaps over 100 us left out: the engine's setup, every hook on the path and the draw call, plus this count's own overhead."));
	const uint64_t removable4 = totals.drawsInGroups4 - totals.instancedDraws4;
	ImGui::Text(T(TKEY("saving_strict"), "Upper bound, every strict repeat removed: %.2f ms per frame"), PerFrame(totals.repeats[kStrict], frames) * usPerDraw / 1000.0);
	ImGui::Text(T(TKEY("saving_4"), "Keys drawn 4 times or more only: %.2f ms per frame"), PerFrame(removable4, frames) * usPerDraw / 1000.0);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("saving_tooltip"), "Before the cost of building and uploading the instance data, which an instanced draw adds back."));

	ImGui::SeparatorText(T(TKEY("per_draw_data"), "Static draws carrying per-draw feature data"));
	ImGui::Text(T(TKEY("detail_maps"), "Detail Maps variant: %.0f"), PerFrame(totals.detailMapDraws, frames));
	ImGui::Text(T(TKEY("tree_bend"), "Tree Wind bend: %.0f"), PerFrame(totals.treeBendDraws, frames));
	ImGui::Text(T(TKEY("living_windows"), "Living Windows glass: %.0f"), PerFrame(totals.livingWindowDraws, frames));
	ImGui::Text(T(TKEY("unflushed"), "Finished without a state flush: %.0f"), PerFrame(totals.unflushed, frames));
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("unflushed_tooltip"), "Should stay near 0. A high value means the pixel shader and permutation data were read from the next draw's setup, so the strict line is less reliable."));

	ImGui::SeparatorText(T(TKEY("by_target"), "By render target"));
	if (ImGui::BeginTable("##GpuDrivenStaticsTargets", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
		ImGui::TableSetupColumn(T(TKEY("col_target"), "Render target"));
		ImGui::TableSetupColumn(T(TKEY("col_static_draws"), "Static draws per frame"));
		ImGui::TableSetupColumn(T(TKEY("col_strict_repeats"), "Strict repeats per frame"));
		ImGui::TableHeadersRow();
		for (const auto& [index, target] : targets) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			const auto name = magic_enum::enum_name(static_cast<RE::RENDER_TARGET>(index));
			ImGui::Text("%u %.*s", index, static_cast<int>(name.size()), name.data());  // i18n-ignore: engine identifier
			ImGui::TableNextColumn();
			ImGui::Text("%.0f", PerFrame(target.staticDraws, frames));  // i18n-ignore: number
			ImGui::TableNextColumn();
			ImGui::Text("%.0f", PerFrame(target.strictRepeats, frames));  // i18n-ignore: number
		}
		ImGui::EndTable();
	}

	if (counting) {
		ImGui::TextDisabled("%s", T(TKEY("top_after"), "The most repeated meshes are listed when the count ends."));
		return;
	}

	ImGui::SeparatorText(T(TKEY("top_groups"), "Most drawn strict keys"));
	if (ImGui::BeginTable("##GpuDrivenStaticsTop", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable)) {
		ImGui::TableSetupColumn(T(TKEY("col_draws"), "Draws per frame"));
		ImGui::TableSetupColumn(T(TKEY("col_repeat_frames"), "Frames repeated"));
		ImGui::TableSetupColumn(T(TKEY("col_technique"), "Technique"));
		ImGui::TableSetupColumn(T(TKEY("col_shape"), "Shape"));
		ImGui::TableSetupColumn(T(TKEY("col_texture"), "Diffuse"));
		ImGui::TableHeadersRow();
		for (const auto* group : topGroups) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::Text("%.1f", PerFrame(group->draws, frames));  // i18n-ignore: number
			ImGui::TableNextColumn();
			ImGui::Text("%.0f %%", Share(group->frames, frames));  // i18n-ignore: number
			ImGui::TableNextColumn();
			ImGui::Text("%08X", group->technique);  // i18n-ignore: engine identifier
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Text(group->shape));
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Text(group->texture));
		}
		ImGui::EndTable();
	}
}

#undef I18N_KEY_PREFIX
