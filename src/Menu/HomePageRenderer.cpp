#include "HomePageRenderer.h"

#include "Features/Upscaling.h"
#include "ForkVersion.h"
#include "Globals.h"
#include "I18n/I18n.h"
#include "Menu.h"
#include "Menu/FeatureListRenderer.h"
#include "Menu/Icons/helpers/IconFonts.h"
#include "Menu/IssuesPageRenderer.h"
#include "Menu/MenuIcons.h"
#include "Menu/MenuLinks.h"
#include "Menu/ShaderCacheStatusWidget.h"
#include "Menu/ThemeManager.h"
#include "Profiler.h"
#include "ShaderCache.h"
#include "State.h"
#include "Utils/UI.h"

#define I18N_KEY_PREFIX "menu.home."

namespace
{
	// Cards are laid out in up to three columns, each at least this many font heights wide.
	constexpr float kCardMinWidthEm = 17.0f;

	void OpenPage(std::string_view a_id)
	{
		globals::menu->SelectFeatureMenu(std::string(a_id));
	}

	void RenderStatusCard()
	{
		const auto issues = IssuesPageRenderer::GetFeatureIssueCount() + IssuesPageRenderer::GetConstraintCount();
		const auto failed = globals::shaderCache ? globals::shaderCache->GetFailedTasks() : 0;
		const bool attention = issues > 0 || failed > 0;
		ImGui::PushStyleColor(ImGuiCol_Text, attention ? Util::Colors::GetError() : Util::Colors::GetSuccess());
		{
			Icons::FontGuard glyphFont(Icons::Family::Tabler);
			ImGui::TextUnformatted(attention ? MenuIcons::kIssues : MenuIcons::kCircleCheck);
		}
		ImGui::SameLine();
		ImGui::TextUnformatted(attention ? T(TKEY("needs_attention"), "Needs attention") : T(TKEY("no_issues"), "No issues detected"));
		ImGui::PopStyleColor();
		if (issues > 0)
			ImGui::Text(T(TKEY("issue_count"), "Feature issues: %u"), static_cast<uint32_t>(issues));
		if (failed > 0)
			ImGui::Text(T(TKEY("failed_shaders"), "Shaders that failed to compile: %llu"), static_cast<unsigned long long>(failed));
		if (attention && Util::LabeledButton("##HomeIssues", Icons::TI(MenuIcons::kIssues), T(TKEY("open_issues"), "Open Issues")))
			OpenPage(MenuPageIds::kIssues);
	}

	void RenderPerformanceCard()
	{
		auto* profiler = globals::profiler;
		if (profiler)
			profiler->KeepActive();
		const auto frame = profiler ? profiler->GetFrameStats() : Profiler::FrameStats{};
		if (frame.count > 0 && frame.avgMs > 0.0f) {
			ImGui::Text(T(TKEY("frame_time"), "Frame: %.2f ms (%.0f fps)"), frame.avgMs, 1000.0f / frame.avgMs);
			ImGui::TextColored(Util::Colors::GetSecondary(), T(TKEY("frame_percentiles"), "1%% slowest: %.2f ms, 5%%: %.2f ms"), frame.p99Ms, frame.p95Ms);
		} else {
			ImGui::TextColored(Util::Colors::GetSecondary(), "%s", T(TKEY("frame_waiting"), "Measuring..."));
		}
		if (Util::LabeledButton("##HomePerformance", Icons::TI(MenuIcons::kPerformance), T(TKEY("open_performance"), "Feature Costs")))
			OpenPage(MenuPageIds::kPerformance);
	}

	void RenderPresetsCard()
	{
		ImGui::TextWrapped("%s", T(TKEY("presets_text"), "Apply a look in one click, or save yours to share it."));
		if (Util::LabeledButton("##HomePresets", Icons::TI(MenuIcons::kPresets), T(TKEY("open_presets"), "Browse Presets")))
			OpenPage(MenuPageIds::kPresets);
	}

	void RenderShaderCard()
	{
		auto* cache = globals::shaderCache;
		if (!cache)
			return;
		const auto total = cache->GetTotalTasks();
		const auto done = cache->GetCompletedTasks() + cache->GetFailedTasks();
		if (cache->IsCompiling() && total > 0)
			ImGui::Text(T(TKEY("compiling"), "Compiling: %llu / %llu"), static_cast<unsigned long long>(done), static_cast<unsigned long long>(total));
		else
			ImGui::TextColored(Util::Colors::GetSuccess(), "%s", T(TKEY("shaders_ready"), "Shaders ready"));
		ShaderCacheStatusWidget::DrawBreakdownBar();
		ShaderCacheStatusWidget::DrawBreakdownLegend();
	}

	const char* UpscalerName(Upscaling::UpscaleMethod a_method)
	{
		switch (a_method) {
		case Upscaling::UpscaleMethod::kNONE:
			return T(TKEY("upscaler_off"), "Off");
		case Upscaling::UpscaleMethod::kTAA:
			return "TAA";  // i18n-ignore: product name
		case Upscaling::UpscaleMethod::kFSR:
			return "AMD FSR";  // i18n-ignore: product name
		case Upscaling::UpscaleMethod::kDLSS:
			return "NVIDIA DLSS";  // i18n-ignore: product name
		default:
			return "?";  // i18n-ignore: placeholder
		}
	}

	void RenderGpuCard()
	{
		const auto& adapter = globals::state->adapterDescription;
		ImGui::TextWrapped("%s", adapter.empty() ? T(TKEY("gpu_unknown"), "Unknown adapter") : adapter.c_str());
		if (globals::features::upscaling.loaded)
			ImGui::Text(T(TKEY("upscaler"), "Upscaler: %s"), UpscalerName(globals::features::upscaling.GetUpscaleMethod()));
	}

	void RenderGameCard()
	{
		ImGui::Text(T(TKEY("astral_version"), "Astral Shaders %s"), Fork::GetVersionString().c_str());
		const auto version = REL::Module::get().version();
		ImGui::Text(T(TKEY("game_version"), "Skyrim %u.%u.%u"), version[0], version[1], version[2]);
		if (auto* player = RE::PlayerCharacter::GetSingleton(); player && player->GetParentCell()) {
			const char* place = player->GetParentCell()->GetFullName();
			if (place && *place)
				ImGui::TextWrapped(T(TKEY("location"), "Location: %s"), place);
		}
	}

	void RenderLinks()
	{
		bool first = true;
		for (const auto link : MenuLinks::kAll) {
			if (!first)
				ImGui::SameLine();
			first = false;
			ImGui::PushID(static_cast<int>(link));
			if (Util::LabeledButton("##Link", Icons::TI(MenuIcons::kExternal), MenuLinks::GetLabel(link)))
				MenuLinks::Open(link);
			ImGui::PopID();
		}
	}
}

void HomePageRenderer::RenderHomePage()
{
	if (!ImGui::BeginChild("##HomePage")) {
		ImGui::EndChild();
		return;
	}
	{
		MenuFonts::FontRoleGuard title(Menu::FontRole::Title);
		ImGui::TextUnformatted(T(TKEY("title"), "Home"));
	}
	ImGui::Separator();

	const float minimumColumnWidth = ImGui::GetFontSize() * kCardMinWidthEm;
	const float columnGap = ImGui::GetStyle().CellPadding.x * 2.0f;
	const int columns = std::clamp(static_cast<int>((ImGui::GetContentRegionAvail().x + columnGap) / (minimumColumnWidth + columnGap)), 1, 3);
	constexpr auto tableFlags = ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_NoSavedSettings;
	if (ImGui::BeginTable("##HomeDashboard", columns, tableFlags)) {
		const auto card = [](const char* id, const char* icon, const char* title, void (*body)()) {
			ImGui::TableNextColumn();
			Util::SectionCard section(id, icon, title);
			body();
		};
		card("##HomeStatus", MenuIcons::kCircleCheck, T(TKEY("status"), "Status"), RenderStatusCard);
		card("##HomePerf", MenuIcons::kPerformance, T(TKEY("performance"), "Performance"), RenderPerformanceCard);
		card("##HomePresets", MenuIcons::kPresets, T("menu.features.presets", "Presets"), RenderPresetsCard);
		card("##HomeShaders", MenuIcons::kShaders, T(TKEY("shader_cache"), "Shader Cache"), RenderShaderCard);
		card("##HomeGpu", MenuIcons::kGpu, T(TKEY("gpu"), "GPU"), RenderGpuCard);
		card("##HomeGame", MenuIcons::kGame, T(TKEY("game"), "Game"), RenderGameCard);
		ImGui::EndTable();
	}
	ImGui::Spacing();
	RenderLinks();
	ImGui::EndChild();
}

#undef I18N_KEY_PREFIX
