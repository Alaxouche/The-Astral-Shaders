#include "PerformanceRenderer.h"

#include "Features/PerformanceOverlay.h"
#include "Globals.h"
#include "I18n/I18n.h"
#include "Menu.h"
#include "Menu/FeatureListRenderer.h"
#include "Menu/Fonts.h"
#include "Menu/Icons/helpers/IconFonts.h"
#include "Menu/MenuIcons.h"
#include "Menu/ProfilingRenderer.h"
#include "Profiler.h"
#include "Utils/UI.h"

#define I18N_KEY_PREFIX "menu.performance."

namespace
{
	void RenderFrameSummary()
	{
		auto* profiler = globals::profiler;
		const auto frame = profiler ? profiler->GetFrameStats() : Profiler::FrameStats{};
		if (frame.count == 0 || frame.avgMs <= 0.0f) {
			ImGui::TextColored(Util::Colors::GetSecondary(), "%s", T(TKEY("waiting"), "Measuring the next frames..."));
			return;
		}
		constexpr auto flags = ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings;
		if (ImGui::BeginTable("##PerfFrame", 4, flags)) {
			const auto stat = [](const char* label, const char* format, float value) {
				ImGui::TableNextColumn();
				ImGui::TextColored(Util::Colors::GetSecondary(), "%s", label);
				MenuFonts::FontRoleGuard big(Menu::FontRole::Heading);
				ImGui::Text(format, value);
			};
			stat(T(TKEY("fps"), "Frame rate"), "%.0f fps", 1000.0f / frame.avgMs);  // i18n-ignore: unit format
			stat(T(TKEY("average"), "Average frame"), "%.2f ms", frame.avgMs);      // i18n-ignore: unit format
			stat(T(TKEY("p95"), "5% slowest"), "%.2f ms", frame.p95Ms);             // i18n-ignore: unit format
			stat(T(TKEY("p99"), "1% slowest"), "%.2f ms", frame.p99Ms);             // i18n-ignore: unit format
			ImGui::EndTable();
		}
		ImGui::Spacing();
		ImGui::TextColored(Util::Colors::GetSecondary(), "%s", T(TKEY("budget_hint"), "Where the frame goes. Click a feature to open it."));
		ProfilingRenderer::RenderFrameBudget(frame.avgMs);
	}
}

void PerformanceRenderer::Render()
{
	if (auto* profiler = globals::profiler)
		profiler->KeepActive();

	if (!ImGui::BeginChild("##PerformancePage")) {
		ImGui::EndChild();
		return;
	}
	{
		MenuFonts::FontRoleGuard title(Menu::FontRole::Title);
		ImGui::TextUnformatted(T(TKEY("title"), "Performance"));
	}
	ImGui::Separator();

	{
		Util::SectionCard card("##PerfSummary", MenuIcons::kPerformance, T(TKEY("frame"), "This Frame"));
		RenderFrameSummary();
	}
	{
		Util::SectionCard card("##PerfCosts", MenuIcons::kProfiling, T(TKEY("costs"), "Cost by Feature"));
		ImGui::TextColored(Util::Colors::GetSecondary(), "%s",
			T(TKEY("costs_hint"), "Each feature's GPU or CPU time per frame. Turn the costliest off on their own page to see what they buy you."));
		// A fixed height: the card resizes to its content, so a table filling the remaining height would chase it.
		ProfilingRenderer::RenderStatistics(true, true, ImGui::GetTextLineHeightWithSpacing() * 18.0f);
	}
	{
		Util::SectionCard card("##PerfOverlay", ICON_TI_PICTURE_IN_PICTURE_ON, T(TKEY("overlay"), "On-Screen Overlay"));
		auto& overlay = globals::features::performanceOverlay;
		if (overlay.loaded)
			overlay.DrawSettings();
		else
			ImGui::TextColored(Util::Colors::GetSecondary(), "%s", T(TKEY("overlay_off"), "The Performance Overlay feature is not loaded."));
	}
	if (Util::LabeledButton("##PerfAdvanced", Icons::TI(ICON_TI_FLASK), T(TKEY("open_profiling"), "Captures and Exports (Advanced)")))
		globals::menu->SelectFeatureMenu(std::string(MenuPageIds::kProfiling));

	ImGui::EndChild();
}

#undef I18N_KEY_PREFIX
