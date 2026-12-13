#include "SkinFlowBridge.h"

#include "I18n/I18n.h"
#include "Utils/UI.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace
{
	constexpr const char* kIniPath = "Data\\SKSE\\Plugins\\SkinFlow.ini";

	std::string Trim(std::string_view a_text)
	{
		const auto first = a_text.find_first_not_of(" \t\r");
		if (first == std::string_view::npos)
			return {};
		const auto last = a_text.find_last_not_of(" \t\r");
		return std::string(a_text.substr(first, last - first + 1));
	}

	std::string Lower(std::string a_text)
	{
		std::transform(a_text.begin(), a_text.end(), a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_text;
	}

	struct IniKey
	{
		const char* section;
		const char* name;
		enum class Kind
		{
			Bool,
			Int,
			Float
		} kind;
		void* value;
	};
}

void SkinFlowBridge::Resolve()
{
	resolved = true;
	const HMODULE module = GetModuleHandleW(L"SkinFlow.dll");
	if (!module) {
		logger::info("[Advanced Skin] SkinFlow.dll not loaded, built-in wetness only");
		return;
	}
	const auto getVersion = reinterpret_cast<SkinFlow_GetApiVersion_t>(GetProcAddress(module, "SkinFlow_GetApiVersion"));
	apiVersion = getVersion ? getVersion() : 0;
	if (apiVersion != SKINFLOW_API_VERSION) {
		logger::warn("[Advanced Skin] SkinFlow.dll API version {} (expected {}), ignored", apiVersion, SKINFLOW_API_VERSION);
		return;
	}
	getSurface = reinterpret_cast<SkinFlow_GetSurface_t>(GetProcAddress(module, "SkinFlow_GetSurface"));
	logger::info("[Advanced Skin] SkinFlow.dll API {} found, surfaces bound at t{} / t{}", apiVersion, kTextureSlot, kWaterSlot);
}

bool SkinFlowBridge::Available()
{
	if (!resolved)
		Resolve();
	return getSurface != nullptr;
}

SkinFlowBridge::Params SkinFlowBridge::Bind(ID3D11DeviceContext* a_context, RE::BSRenderPass* a_pass)
{
	if (!resolved)
		Resolve();
	SkinFlowSurface surface{};
	if (!getSurface || !a_context || !a_pass || !getSurface(a_pass, &surface) || !surface.srv || !surface.water)
		return {};
	a_context->PSSetShaderResources(kTextureSlot, 1, &surface.srv);
	a_context->PSSetShaderResources(kWaterSlot, 1, &surface.water);
	return {
		float4(1.0f, static_cast<float>(surface.view), surface.amount, surface.uvScale),
		float4(surface.look.dropSize, surface.look.sheen, 0.0f, 0.0f)
	};
}

bool SkinFlowBridge::LoadIni()
{
	iniTried = true;
	iniLoaded = false;
	std::ifstream file(kIniPath, std::ios::binary);
	if (!file) {
		iniMessage = T("feature.skin.skinflow.ini_missing", "SkinFlow.ini was not found in Data\\SKSE\\Plugins.");
		return false;
	}
	const std::vector<IniKey> keys{
		{ "general", "benabled", IniKey::Kind::Bool, &ini.enabled },
		{ "general", "idebugview", IniKey::Kind::Int, &ini.debugView },
		{ "general", "imaxresolution", IniKey::Kind::Int, &ini.maxResolution },
		{ "general", "imaxsurfaces", IniKey::Kind::Int, &ini.maxSurfaces },
		{ "general", "istatsinterval", IniKey::Kind::Int, &ini.statsInterval },
		{ "look", "famount", IniKey::Kind::Float, &ini.amount },
		{ "look", "fdropsize", IniKey::Kind::Float, &ini.dropSize },
		{ "look", "fsheen", IniKey::Kind::Float, &ini.sheen },
		{ "simulation", "fsweatrate", IniKey::Kind::Float, &ini.sweatRate },
		{ "simulation", "fporeshare", IniKey::Kind::Float, &ini.poreShare },
		{ "simulation", "frunspeed", IniKey::Kind::Float, &ini.runSpeed },
		{ "simulation", "fevaporation", IniKey::Kind::Float, &ini.evaporation },
		{ "simulation", "fresidual", IniKey::Kind::Float, &ini.residual },
		{ "simulation", "fcellsize", IniKey::Kind::Float, &ini.cellSize },
		{ "simulation", "bconnectseams", IniKey::Kind::Bool, &ini.connectSeams },
	};
	std::string line;
	std::string section;
	while (std::getline(file, line)) {
		const auto text = Trim(line);
		if (text.empty() || text[0] == ';' || text[0] == '#')
			continue;
		if (text.front() == '[' && text.back() == ']') {
			section = Lower(Trim(std::string_view(text).substr(1, text.size() - 2)));
			continue;
		}
		const auto equals = text.find('=');
		if (equals == std::string::npos)
			continue;
		const auto name = Lower(Trim(std::string_view(text).substr(0, equals)));
		auto value = Trim(std::string_view(text).substr(equals + 1));
		if (const auto comment = value.find(';'); comment != std::string::npos)
			value = Trim(std::string_view(value).substr(0, comment));
		for (const auto& key : keys) {
			if (section != key.section || name != key.name)
				continue;
			try {
				switch (key.kind) {
				case IniKey::Kind::Bool:
					*static_cast<bool*>(key.value) = std::stoi(value) != 0;
					break;
				case IniKey::Kind::Int:
					*static_cast<int*>(key.value) = std::stoi(value);
					break;
				case IniKey::Kind::Float:
					*static_cast<float*>(key.value) = std::stof(value);
					break;
				}
			} catch (const std::exception&) {
				logger::warn("[Advanced Skin] SkinFlow.ini: unreadable value for {} ({})", name, value);
			}
		}
	}
	iniLoaded = true;
	iniMessage.clear();
	return true;
}

bool SkinFlowBridge::SaveIni()
{
	std::string original;
	{
		std::ifstream file(kIniPath, std::ios::binary);
		if (!file) {
			iniMessage = T("feature.skin.skinflow.ini_missing", "SkinFlow.ini was not found in Data\\SKSE\\Plugins.");
			return false;
		}
		std::ostringstream buffer;
		buffer << file.rdbuf();
		original = buffer.str();
	}
	const bool crlf = original.find("\r\n") != std::string::npos;
	const auto number = [](float a_value) { return std::format("{:g}", a_value); };
	const std::vector<std::tuple<std::string, std::string, std::string>> values{
		{ "general", "bEnabled", ini.enabled ? "1" : "0" },
		{ "general", "iDebugView", std::to_string(ini.debugView) },
		{ "general", "iMaxResolution", std::to_string(ini.maxResolution) },
		{ "general", "iMaxSurfaces", std::to_string(ini.maxSurfaces) },
		{ "general", "iStatsInterval", std::to_string(ini.statsInterval) },
		{ "look", "fAmount", number(ini.amount) },
		{ "look", "fDropSize", number(ini.dropSize) },
		{ "look", "fSheen", number(ini.sheen) },
		{ "simulation", "fSweatRate", number(ini.sweatRate) },
		{ "simulation", "fPoreShare", number(ini.poreShare) },
		{ "simulation", "fRunSpeed", number(ini.runSpeed) },
		{ "simulation", "fEvaporation", number(ini.evaporation) },
		{ "simulation", "fResidual", number(ini.residual) },
		{ "simulation", "fCellSize", number(ini.cellSize) },
		{ "simulation", "bConnectSeams", ini.connectSeams ? "1" : "0" },
	};
	std::vector<std::string> lines;
	{
		std::istringstream stream(original);
		std::string line;
		while (std::getline(stream, line)) {
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			lines.push_back(line);
		}
	}
	std::vector<bool> written(values.size(), false);
	std::string section;
	for (auto& line : lines) {
		const auto text = Trim(line);
		if (text.empty() || text[0] == ';' || text[0] == '#')
			continue;
		if (text.front() == '[' && text.back() == ']') {
			section = Lower(Trim(std::string_view(text).substr(1, text.size() - 2)));
			continue;
		}
		const auto equals = text.find('=');
		if (equals == std::string::npos)
			continue;
		const auto name = Lower(Trim(std::string_view(text).substr(0, equals)));
		for (size_t i = 0; i < values.size(); ++i) {
			const auto& [keySection, keyName, keyValue] = values[i];
			if (section == keySection && name == Lower(keyName)) {
				line = keyName + "=" + keyValue;
				written[i] = true;
			}
		}
	}
	for (size_t i = 0; i < values.size(); ++i) {
		if (written[i])
			continue;
		const auto& [keySection, keyName, keyValue] = values[i];
		size_t insertAt = lines.size();
		bool sectionFound = false;
		std::string current;
		for (size_t l = 0; l < lines.size(); ++l) {
			const auto text = Trim(lines[l]);
			if (!text.empty() && text.front() == '[' && text.back() == ']') {
				if (sectionFound) {
					insertAt = l;
					break;
				}
				current = Lower(Trim(std::string_view(text).substr(1, text.size() - 2)));
				sectionFound = current == keySection;
			}
		}
		if (!sectionFound) {
			lines.push_back("");
			lines.push_back("[" + std::string(keySection == "look" ? "Look" : keySection == "simulation" ? "Simulation" :
			                                                                                               "General") +
							"]");
			insertAt = lines.size();
		}
		lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(insertAt), keyName + "=" + keyValue);
	}
	std::ofstream file(kIniPath, std::ios::binary | std::ios::trunc);
	if (!file) {
		iniMessage = T("feature.skin.skinflow.ini_write_failed", "SkinFlow.ini could not be written.");
		return false;
	}
	const char* newline = crlf ? "\r\n" : "\n";
	for (const auto& line : lines)
		file << line << newline;
	iniMessage = T("feature.skin.skinflow.ini_saved", "Saved to SkinFlow.ini.");
	return true;
}

void SkinFlowBridge::DrawSettings()
{
	if (!ImGui::CollapsingHeader(T("feature.skin.skinflow.header", "SkinFlow (simulated sweat)")))
		return;

	if (Available()) {
		ImGui::TextWrapped("%s", T("feature.skin.skinflow.status_found", "SkinFlow.dll is loaded: its sweat is drawn through Advanced Skin (textures t117 / t118)."));
	} else if (apiVersion != 0) {
		ImGui::TextWrapped("%s", T("feature.skin.skinflow.status_api", "SkinFlow.dll is loaded but its API version does not match this build, so its sweat is not drawn."));
	} else {
		ImGui::TextWrapped("%s", T("feature.skin.skinflow.status_missing", "SkinFlow.dll is not loaded. Enable the SkinFlow mod (without its own CommunityShaders.dll and shaders) and restart the game."));
	}

	if (!iniTried)
		LoadIni();
	if (Util::Button(T("feature.skin.skinflow.reload", "Reload SkinFlow.ini")))
		LoadIni();
	if (!iniMessage.empty()) {
		ImGui::SameLine();
		ImGui::TextUnformatted(iniMessage.c_str());
	}
	if (!iniLoaded)
		return;

	bool save = false;
	const auto commit = [&save]() {
		if (ImGui::IsItemDeactivatedAfterEdit())
			save = true;
	};

	ImGui::SeparatorText(T("feature.skin.skinflow.look", "Look (applies within a second)"));
	ImGui::SliderFloat(T("feature.skin.skinflow.amount", "Sweat amount"), &ini.amount, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.amount_tooltip", "Sweat on every simulated actor, 0 to 1. SkinFlow's author uses it as a test value until exertion drives it; Advanced Skin's own exertion sweat adds to it."));
	ImGui::SliderFloat(T("feature.skin.skinflow.drop_size", "Drop size"), &ini.dropSize, 0.2f, 2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.drop_size_tooltip", "Drawn drop size multiplier. The simulation decides where drops are."));
	ImGui::SliderFloat(T("feature.skin.skinflow.sheen", "Sheen"), &ini.sheen, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.sheen_tooltip", "Gloss of the film the water leaves on the skin."));
	const char* views[] = { T("feature.skin.skinflow.view_sweat", "Sweat"), T("feature.skin.skinflow.view_gravity", "Debug: gravity colours"),
		T("feature.skin.skinflow.view_water", "Debug: water heat map") };
	ImGui::Combo(T("feature.skin.skinflow.view", "View"), &ini.debugView, views, IM_ARRAYSIZE(views));
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.view_tooltip", "Gravity: speckles sliding downhill, red on steep skin, blue on flat, magenta where nothing is covered. Water: the simulated water per texel."));

	ImGui::SeparatorText(T("feature.skin.skinflow.simulation", "Simulation (applies within a second)"));
	ImGui::SliderFloat(T("feature.skin.skinflow.sweat_rate", "Sweat rate"), &ini.sweatRate, 0.0f, 2.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.sweat_rate_tooltip", "Water per square world unit and second at full sweat, coming out of the pores."));
	ImGui::SliderFloat(T("feature.skin.skinflow.pore_share", "Pore share"), &ini.poreShare, 0.02f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.pore_share_tooltip", "Share of the skin that sweats. Lower gives fewer beads, further apart, each filling faster."));
	ImGui::SliderFloat(T("feature.skin.skinflow.run_speed", "Run speed"), &ini.runSpeed, 0.05f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.run_speed_tooltip", "World units per second of a drop running down vertical skin."));
	ImGui::SliderFloat(T("feature.skin.skinflow.evaporation", "Evaporation"), &ini.evaporation, 0.0f, 0.5f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.evaporation_tooltip", "Water drying per square world unit and second."));
	ImGui::SliderFloat(T("feature.skin.skinflow.residual", "Trail wetness"), &ini.residual, 0.0f, 0.5f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.residual_tooltip", "Water a running drop leaves on each texel it crosses (the wet trail)."));
	ImGui::SliderFloat(T("feature.skin.skinflow.cell_size", "Drop cell size"), &ini.cellSize, 0.05f, 0.5f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.cell_size_tooltip", "World units per simulated texel: the size of one drop, the same on every body part. Changing it restarts the simulation on every surface."));
	ImGui::Checkbox(T("feature.skin.skinflow.connect_seams", "Drops cross seams"), &ini.connectSeams);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.connect_seams_tooltip", "Drops run on across texture seams and from one body part to the next (neck, wrists, ankles). Off: they vanish there."));

	ImGui::SeparatorText(T("feature.skin.skinflow.startup", "Startup (restart the game)"));
	ImGui::Checkbox(T("feature.skin.skinflow.enabled", "SkinFlow enabled"), &ini.enabled);
	commit();
	ImGui::SliderInt(T("feature.skin.skinflow.max_resolution", "Largest surface (texels)"), &ini.maxResolution, 256, 2048, "%d", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.max_resolution_tooltip", "Largest simulated surface in texels per side. Each body part gets the size that gives it the drop cell size."));
	ImGui::SliderInt(T("feature.skin.skinflow.max_surfaces", "Simulated surfaces"), &ini.maxSurfaces, 1, 128, "%d", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.max_surfaces_tooltip", "Actor and UV layout pairs simulated at once. An actor takes about 4 (head, body, hands, feet); 48 is about 25-40 MB of video memory. Only actors on screen cost GPU time."));
	ImGui::SliderInt(T("feature.skin.skinflow.stats_interval", "Stats interval (frames)"), &ini.statsInterval, 0, 6000, "%d", ImGuiSliderFlags_AlwaysClamp);
	commit();
	Util::AddTooltip(T("feature.skin.skinflow.stats_interval_tooltip", "Frames between stats lines in SkinFlow.log, 0 = off."));

	if (save)
		SaveIni();
}
