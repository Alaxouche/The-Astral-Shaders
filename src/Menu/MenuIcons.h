#pragma once

#include "IconsTabler.h"

#include <string_view>

/**
 * @brief The one Tabler glyph for each concept the menu shows.
 *
 * Every surface that names one of these concepts (nav, header, Home cards, palette,
 * status bar, toasts) uses the glyph from here so the same idea always looks the same.
 */
namespace MenuIcons
{
	inline constexpr const char* kHome = ICON_TI_HOME;
	inline constexpr const char* kPresets = ICON_TI_PALETTE;
	inline constexpr const char* kCSEditor = ICON_TI_ADJUSTMENTS_HORIZONTAL;
	inline constexpr const char* kSettings = ICON_TI_SETTINGS;
	inline constexpr const char* kAdvanced = ICON_TI_TOOLS;
	inline constexpr const char* kProfiling = ICON_TI_CHART_BAR;
	inline constexpr const char* kIssues = ICON_TI_ALERT_TRIANGLE;
	inline constexpr const char* kShaders = ICON_TI_APERTURE;
	inline constexpr const char* kLocations = ICON_TI_MAP_PIN;
	inline constexpr const char* kTestScene = ICON_TI_PHOTO;
	inline constexpr const char* kSave = ICON_TI_DEVICE_FLOPPY;
	inline constexpr const char* kRestore = ICON_TI_RESTORE;
	inline constexpr const char* kClearCache = ICON_TI_TRASH;
	inline constexpr const char* kSearch = ICON_TI_SEARCH;
	inline constexpr const char* kHelp = ICON_TI_HELP;
	inline constexpr const char* kPin = ICON_TI_PIN;
	inline constexpr const char* kExternal = ICON_TI_EXTERNAL_LINK;
	inline constexpr const char* kFolder = ICON_TI_FOLDER_OPEN;
	inline constexpr const char* kLogs = ICON_TI_FILE_TEXT;

	// Not declared in IconsTabler.h (it only lists the glyphs used before); codepoints read from the bundled
	// tabler-icons.ttf cmap. All inside the loaded U+EA06..U+FFB2 range.
	inline constexpr const char* kPerformance = "\xEE\xAA\xB1";  // U+eab1 gauge
	inline constexpr const char* kGpu = "\xEE\xBE\x8E";          // U+ef8e cpu
	inline constexpr const char* kGame = "\xEE\xAD\xA3";         // U+eb63 device-gamepad
	inline constexpr const char* kDisplay = "\xEE\xAA\x89";      // U+ea89 device-desktop
	inline constexpr const char* kPlant = "\xEE\xB5\x90";        // U+ed50 plant
	inline constexpr const char* kMountain = "\xEE\xBE\x97";     // U+ef97 mountain
	inline constexpr const char* kTexture = "\xEF\x94\x9B";      // U+f51b texture
	inline constexpr const char* kShadow = "\xEE\xBB\x98";       // U+eed8 shadow
	inline constexpr const char* kCircleCheck = "\xEE\xA9\xA7";  // U+ea67 circle-check

	/** @brief The glyph shown beside a feature category in the feature list (FeatureCategories names). */
	[[nodiscard]] constexpr const char* CategoryIcon(std::string_view a_category)
	{
		if (a_category == "Characters")
			return ICON_TI_USER;
		if (a_category == "Display")
			return kDisplay;
		if (a_category == "Grass & Foliage")
			return kPlant;
		if (a_category == "Landscape & Textures")
			return kMountain;
		if (a_category == "Lighting")
			return ICON_TI_BULB;
		if (a_category == "Materials")
			return kTexture;
		if (a_category == "Post-Processing")
			return ICON_TI_SPARKLES;
		if (a_category == "Shadows")
			return kShadow;
		if (a_category == "Sky & Weather")
			return ICON_TI_CLOUD;
		if (a_category == "Utility")
			return ICON_TI_TOOLS;
		if (a_category == "Water")
			return ICON_TI_DROPLET;
		if (a_category == "Pinned")
			return ICON_TI_PIN;
		return ICON_TI_CATEGORY;
	}
}
