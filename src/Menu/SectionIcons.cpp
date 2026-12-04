#include "SectionIcons.h"

#include <cctype>
#include <cmath>
#include <string>
#include <utility>

#include <detours/detours.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "Menu/Icons/helpers/IconFonts.h"

namespace
{
	bool installed = false;
	bool armed = false;
	bool insideDetour = false;
	ImGuiWindow* armedWindow = nullptr;
	int armedDepth = 0;

	using TreeNodeBehaviorFn = bool (*)(ImGuiID, ImGuiTreeNodeFlags, const char*, const char*);
	// DetourAttach repoints this at a trampoline into the real ImGui function.
	TreeNodeBehaviorFn RealTreeNodeBehavior = &ImGui::TreeNodeBehavior;

	// Tabler codepoints read from the bundled tabler-icons.ttf, all below U+FFFF.
	constexpr const char* kAdjustments = "\xEE\xB0\xB8";  // U+ec38 adjustments-horizontal, the fallback

	// Matched at the start of a word, first match wins, so specific words come before general ones ("snow map" is snow, not a map).
	constexpr std::pair<std::string_view, const char*> kKeywords[]{
		{ "debug", "\xEE\xA9\x88" },           // bug
		{ "statistic", "\xEE\xA9\x99" },       // chart-bar
		{ "profil", "\xEE\xA9\x99" },          // chart-bar
		{ "lightning", "\xEE\xA8\xB8" },       // bolt
		{ "strike", "\xEE\xA8\xB8" },          // bolt
		{ "thunder", "\xEE\xA8\xB8" },         // bolt
		{ "storm", "\xEE\xA9\xB4" },           // cloud-storm
		{ "snow", "\xEE\xB0\x8B" },            // snowflake
		{ "ice", "\xEE\xB0\x8B" },             // snowflake
		{ "frost", "\xEE\xB0\x8B" },           // snowflake
		{ "winter", "\xEE\xB0\x8B" },          // snowflake
		{ "fire", "\xEE\xB0\xAC" },            // flame
		{ "flame", "\xEE\xB0\xAC" },           // flame
		{ "heat", "\xEE\xB0\xAC" },            // flame
		{ "water", "\xEE\xAA\x97" },           // droplet
		{ "rain", "\xEE\xAA\x97" },            // droplet
		{ "wet", "\xEE\xAA\x97" },             // droplet
		{ "puddle", "\xEE\xAA\x97" },          // droplet
		{ "caustic", "\xEE\xAA\x97" },         // droplet
		{ "shore", "\xEE\xAA\x97" },           // droplet
		{ "wind", "\xEE\xB0\xB4" },            // wind
		{ "season", "\xEE\xB5\x8F" },          // leaf
		{ "leaf", "\xEE\xB5\x8F" },            // leaf
		{ "leaves", "\xEE\xB5\x8F" },          // leaf
		{ "tree", "\xEE\xB0\x90" },            // trees
		{ "foliage", "\xEE\xB5\x90" },         // plant
		{ "grass", "\xEE\xB5\x90" },           // plant
		{ "plant", "\xEE\xB5\x90" },           // plant
		{ "cloud", "\xEE\xA9\xB6" },           // cloud
		{ "weather", "\xEE\xA9\xB6" },         // cloud
		{ "fog", "\xEE\xA9\xB6" },             // cloud
		{ "mist", "\xEE\xA9\xB6" },            // cloud
		{ "moon", "\xEE\xAB\xB8" },            // moon
		{ "night", "\xEE\xAB\xB8" },           // moon
		{ "stars", "\xEE\xAB\xB8" },            // moon
		{ "shadow", "\xEE\xBB\x98" },          // shadow
		{ "occlusion", "\xEE\xBB\x98" },       // shadow
		{ "sun", "\xEE\xAC\xB0" },             // sun
		{ "sky", "\xEE\xAC\xB0" },             // sun
		{ "atmospher", "\xEE\xAC\xB0" },       // sun
		{ "light", "\xEE\xA9\x91" },           // bulb
		{ "glow", "\xEE\xA9\x91" },            // bulb
		{ "bright", "\xEE\xA9\x91" },          // bulb
		{ "emissive", "\xEE\xA9\x91" },        // bulb
		{ "interior", "\xEE\xAB\x81" },        // home
		{ "window", "\xEE\xBC\x86" },          // window
		{ "building", "\xEE\xA9\x8F" },        // building
		{ "terrain", "\xEE\xBE\x97" },         // mountain
		{ "landscape", "\xEE\xBE\x97" },       // mountain
		{ "ground", "\xEE\xBE\x97" },          // mountain
		{ "world", "\xEE\xAD\x94" },           // world
		{ "skin", "\xEE\xAD\x8D" },            // user
		{ "hair", "\xEE\xAD\x8D" },            // user
		{ "actor", "\xEE\xAD\x8D" },           // user
		{ "character", "\xEE\xAD\x8D" },       // user
		{ "player", "\xEE\xAD\x8D" },          // user
		{ "camera", "\xEE\xA9\x94" },          // camera
		{ "lens", "\xEE\xAD\x98" },            // aperture
		{ "focus", "\xEE\xAD\x98" },           // aperture
		{ "exposure", "\xEE\xAD\x98" },        // aperture
		{ "bloom", "\xEF\x9B\x97" },           // sparkles
		{ "particle", "\xEE\xBA\x92" },        // grain
		{ "texture", "\xEF\x94\x9B" },         // texture
		{ "material", "\xEF\x94\x9B" },        // texture
		{ "detail", "\xEF\x94\x9B" },          // texture
		{ "color", "\xEE\xAC\x81" },           // palette
		{ "colour", "\xEE\xAC\x81" },          // palette
		{ "tint", "\xEE\xAC\x81" },            // palette
		{ "appearance", "\xEE\xAC\x81" },      // palette
		{ "visual", "\xEE\xAA\x9A" },          // eye
		{ "time", "\xEE\xBE\x93" },            // hourglass
		{ "distance", "\xEE\xBB\x92" },        // ruler-2
		{ "performance", "\xEE\xAA\xB1" },     // gauge
		{ "advanced", "\xEE\xAF\x92" },        // flask
	};

	// Checked after kKeywords, for words too general to win over a subject.
	constexpr std::pair<std::string_view, const char*> kGeneralKeywords[]{
		{ "quality", "\xEE\xAA\xB1" },     // gauge
		{ "optimi", "\xEE\xAA\xB1" },      // gauge
		{ "experimental", "\xEE\xAF\x92" },  // flask
		{ "info", "\xEE\xAB\x85" },        // info-circle
		{ "status", "\xEE\xAB\x85" },      // info-circle
		{ "display", "\xEE\xAA\x89" },     // device-desktop
		{ "screen", "\xEE\xAA\x89" },      // device-desktop
		{ "range", "\xEE\xBB\x92" },       // ruler-2
		{ "size", "\xEE\xBB\x92" },        // ruler-2
		{ "shape", "\xEE\xB9\xBB" },       // dimensions
		{ "anim", "\xEF\x96\x85" },        // keyframes
		{ "general", "\xEE\xAC\xA0" },     // settings
	};

	/** @brief Whether a word starts somewhere in the lower-case text, so "rain" does not match "terrain". */
	bool HasWordStart(const std::string& a_text, std::string_view a_word)
	{
		for (auto pos = a_text.find(a_word); pos != std::string::npos; pos = a_text.find(a_word, pos + 1))
			if (pos == 0 || !std::isalpha(static_cast<unsigned char>(a_text[pos - 1])))
				return true;
		return false;
	}

	bool DetouredTreeNodeBehavior(ImGuiID a_id, ImGuiTreeNodeFlags a_flags, const char* a_label, const char* a_labelEnd)
	{
		ImGuiContext* context = ImGui::GetCurrentContext();
		ImGuiWindow* window = context ? context->CurrentWindow : nullptr;
		if (!armed || insideDetour || !a_label || !window || window != armedWindow || window->DC.TreeDepth != armedDepth)
			return RealTreeNodeBehavior(a_id, a_flags, a_label, a_labelEnd);

		const char* end = a_labelEnd ? a_labelEnd : ImGui::FindRenderedTextEnd(a_label);
		const std::string_view text(a_label, static_cast<size_t>(end - a_label));
		ImFont* iconFont = Icons::GetFont(Icons::Family::Tabler);
		if (text.empty() || !iconFont)
			return RealTreeNodeBehavior(a_id, a_flags, a_label, a_labelEnd);

		const ImGuiContext& g = *context;
		const char* glyph = SectionIcons::GlyphFor(text);
		const float iconSize = g.FontSize * 0.95f;
		const ImVec2 glyphSize = iconFont->CalcTextSizeA(iconSize, FLT_MAX, 0.0f, glyph);

		// The label is pushed right by enough spaces to clear the glyph; the ID comes from a_id, so it does not change.
		const float spaceWidth = std::max(ImGui::CalcTextSize(" ").x, 1.0f);
		const auto spaces = static_cast<size_t>(std::ceil((glyphSize.x + g.Style.ItemInnerSpacing.x) / spaceWidth));
		std::string padded(spaces, ' ');
		padded.append(text);

		// Where TreeNodeBehavior puts the label text, computed the same way before it moves the cursor.
		const bool displayFrame = (a_flags & ImGuiTreeNodeFlags_Framed) != 0;
		const bool useFramePadding = displayFrame || (a_flags & ImGuiTreeNodeFlags_FramePadding) != 0;
		const ImVec2 padding = useFramePadding ? g.Style.FramePadding : ImVec2(g.Style.FramePadding.x, std::min(window->DC.CurrLineTextBaseOffset, g.Style.FramePadding.y));
		const float textOffsetX = g.FontSize + (displayFrame ? padding.x * 3.0f : padding.x * 2.0f);
		const float textOffsetY = useFramePadding ? std::max(g.Style.FramePadding.y, window->DC.CurrLineTextBaseOffset) : window->DC.CurrLineTextBaseOffset;
		const ImVec2 textPos(window->DC.CursorPos.x + textOffsetX, window->DC.CursorPos.y + textOffsetY);

		insideDetour = true;
		const bool open = RealTreeNodeBehavior(a_id, a_flags, padded.data(), padded.data() + padded.size());
		insideDetour = false;

		window->DrawList->AddText(iconFont, iconSize, ImVec2(textPos.x, textPos.y + (g.FontSize - glyphSize.y) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), glyph);
		return open;
	}
}

bool SectionIcons::Install()
{
	if (installed)
		return true;
	DetourTransactionBegin();
	DetourUpdateThread(GetCurrentThread());
	if (const auto result = DetourAttach(reinterpret_cast<PVOID*>(&RealTreeNodeBehavior), reinterpret_cast<PVOID>(&DetouredTreeNodeBehavior)); result != NO_ERROR) {
		DetourTransactionAbort();
		logger::error("SectionIcons: DetourAttach failed for ImGui::TreeNodeBehavior ({}); section headers stay without glyphs", result);
		return false;
	}
	if (const auto result = DetourTransactionCommit(); result != NO_ERROR) {
		logger::error("SectionIcons: DetourTransactionCommit failed ({}); section headers stay without glyphs", result);
		return false;
	}
	installed = true;
	return true;
}

const char* SectionIcons::GlyphFor(std::string_view a_label)
{
	std::string lower(a_label);
	for (auto& c : lower)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	for (const auto& [word, glyph] : kKeywords)
		if (HasWordStart(lower, word))
			return glyph;
	for (const auto& [word, glyph] : kGeneralKeywords)
		if (HasWordStart(lower, word))
			return glyph;
	return kAdjustments;
}

SectionIcons::Scope::Scope() :
	previousArmed(armed),
	previousWindow(armedWindow),
	previousDepth(armedDepth)
{
	ImGuiWindow* window = ImGui::GetCurrentWindowRead();
	armed = window != nullptr;
	armedWindow = window;
	armedDepth = window ? window->DC.TreeDepth : 0;
}

SectionIcons::Scope::~Scope()
{
	armed = previousArmed;
	armedWindow = previousWindow;
	armedDepth = previousDepth;
}
