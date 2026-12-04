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
	inline constexpr const char* kPerformance = "îª±";  // U+eab1 gauge
	inline constexpr const char* kGpu = "î¾";          // U+ef8e cpu
	inline constexpr const char* kGame = "î­£";         // U+eb63 device-gamepad
	inline constexpr const char* kDisplay = "îª";      // U+ea89 device-desktop
	inline constexpr const char* kPlant = "îµ";        // U+ed50 plant
	inline constexpr const char* kMountain = "î¾";     // U+ef97 mountain
	inline constexpr const char* kTexture = "ï";      // U+f51b texture
	inline constexpr const char* kShadow = "î»";       // U+eed8 shadow
	inline constexpr const char* kCircleCheck = "î©§";  // U+ea67 circle-check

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

	/**
	 * @brief Sidebar glyph of a feature: its own where one fits, otherwise its category's. Tabler codepoints read
	 * from the bundled tabler-icons.ttf, all below U+FFFF, which the atlas cannot go past.
	 */
	[[nodiscard]] constexpr const char* FeatureIcon(std::string_view a_shortName, std::string_view a_category)
	{
		if (a_shortName == "ActorSnow")
			return "\xEE\xB0\x8B";  // U+ec0b
		if (a_shortName == "BloodAndDirt")
			return "\xEE\xBA\x81";  // U+ee81
		if (a_shortName == "CameraFX")
			return "\xEE\xA9\x94";  // U+ea54
		if (a_shortName == "CapsuleShadows")
			return "\xEF\xAB\xA3";  // U+fae3
		if (a_shortName == "CausticLight")
			return "\xEE\xB6\x82";  // U+ed82
		if (a_shortName == "CloudShadows")
			return "\xEE\xB3\x99";  // U+ecd9
		if (a_shortName == "DetailMaps")
			return "\xEF\x94\x9B";  // U+f51b
		if (a_shortName == "DynamicCubemaps")
			return "\xEF\xAA\x97";  // U+fa97
		if (a_shortName == "Effects11")
			return "\xEE\xAF\x8B";  // U+ebcb
		if (a_shortName == "ExponentialHeightFog")
			return "\xEE\xB0\xB0";  // U+ec30
		if (a_shortName == "ExtendedMaterials")
			return "\xEE\xBB\xB7";  // U+eef7
		if (a_shortName == "ExtendedTranslucency")
			return "\xEE\xAB\x8A";  // U+eaca
		if (a_shortName == "FurShells")
			return "\xEE\xBA\x8B";  // U+ee8b
		if (a_shortName == "GrassCollision")
			return "\xEE\xB5\xBE";  // U+ed7e
		if (a_shortName == "GrassLighting")
			return "\xEE\xB5\x90";  // U+ed50
		if (a_shortName == "GrassOptimizations")
			return "\xEF\x85\xBD";  // U+f17d
		if (a_shortName == "HDRDisplay")
			return "\xEE\xAA\x8D";  // U+ea8d
		if (a_shortName == "HairBacklighting")
			return "\xEE\xAE\xB8";  // U+ebb8
		if (a_shortName == "HairSpecular")
			return "\xEE\xAE\xB8";  // U+ebb8
		if (a_shortName == "HeatHaze")
			return "\xEE\xB0\xAC";  // U+ec2c
		if (a_shortName == "HiZOcclusion")
			return "\xEE\xB3\xB0";  // U+ecf0
		if (a_shortName == "HorizonFix")
			return "\xEE\xB0\xB1";  // U+ec31
		if (a_shortName == "ImageBasedLighting")
			return "\xEE\xAD\x94";  // U+eb54
		if (a_shortName == "InteriorSun")
			return "\xEE\xAB\x81";  // U+eac1
		if (a_shortName == "LODBlending")
			return "\xEF\xBA\xB0";  // U+feb0
		if (a_shortName == "LandscapeSeams")
			return "\xEE\xAA\xBA";  // U+eaba
		if (a_shortName == "LinearLighting")
			return "\xEE\xA9\x9C";  // U+ea5c
		if (a_shortName == "LivingWindows")
			return "\xEE\xBC\x86";  // U+ef06
		if (a_shortName == "MotionBlur")
			return "\xEE\xB0\xB4";  // U+ec34
		if (a_shortName == "NRD")
			return "\xEE\xAA\xA5";  // U+eaa5
		if (a_shortName == "NeuralRendering")
			return "\xEF\x96\x9F";  // U+f59f
		if (a_shortName == "NightEye")
			return "\xEE\xAA\x9A";  // U+ea9a
		if (a_shortName == "ParticleSim")
			return "\xEE\xBA\x92";  // U+ee92
		if (a_shortName == "PerformanceOverlay")
			return "\xEE\xAA\xB1";  // U+eab1
		if (a_shortName == "ProceduralLightning")
			return "\xEE\xA8\xB8";  // U+ea38
		if (a_shortName == "ProceduralNightSky")
			return "\xEE\xB3\xA7";  // U+ece7
		if (a_shortName == "RainRefraction")
			return "\xEE\xA9\xB2";  // U+ea72
		if (a_shortName == "Rainbows")
			return "\xEE\xB6\xBC";  // U+edbc
		if (a_shortName == "ReverseZ")
			return "\xEE\xB6\xAC";  // U+edac
		if (a_shortName == "ScreenSpaceGI")
			return "\xEE\xBF\xB3";  // U+eff3
		if (a_shortName == "ScreenSpaceReflections")
			return "\xEE\xAA\xA8";  // U+eaa8
		if (a_shortName == "ScreenSpaceShadows")
			return "\xEE\xBB\x98";  // U+eed8
		if (a_shortName == "Screenshot")
			return "\xEF\x88\x81";  // U+f201
		if (a_shortName == "Seasons")
			return "\xEE\xB5\x8F";  // U+ed4f
		if (a_shortName == "Skin")
			return "\xEE\xAD\x8D";  // U+eb4d
		if (a_shortName == "SkySync")
			return "\xEE\xAC\x93";  // U+eb13
		if (a_shortName == "Skylighting")
			return "\xEE\xB3\x99";  // U+ecd9
		if (a_shortName == "SnowCover")
			return "\xEE\xB0\x8B";  // U+ec0b
		if (a_shortName == "SnowDeformation")
			return "\xEE\xBF\x92";  // U+efd2
		if (a_shortName == "SubsurfaceScattering")
			return "\xEE\xB0\xAE";  // U+ec2e
		if (a_shortName == "TerrainBlending")
			return "\xEF\xBA\xB0";  // U+feb0
		if (a_shortName == "TerrainHelper")
			return "\xEE\xAB\xA9";  // U+eae9
		if (a_shortName == "TerrainShadows")
			return "\xEE\xBE\x97";  // U+ef97
		if (a_shortName == "TerrainVariation")
			return "\xEE\xAA\xBA";  // U+eaba
		if (a_shortName == "TreeWind")
			return "\xEE\xBC\x81";  // U+ef01
		if (a_shortName == "UnifiedWater")
			return "\xEE\xAA\x97";  // U+ea97
		if (a_shortName == "Upscaling")
			return "\xEE\xA8\xA8";  // U+ea28
		if (a_shortName == "VanillaFresnel")
			return "\xEE\xBF\xB3";  // U+eff3
		if (a_shortName == "ViewAtmosphere")
			return "\xEE\xBE\xAA";  // U+efaa
		if (a_shortName == "VolumetricLighting")
			return "\xEF\x88\xB6";  // U+f236
		if (a_shortName == "VolumetricShadows")
			return "\xEE\xA9\xB4";  // U+ea74
		if (a_shortName == "WaterCustomization")
			return "\xEE\xBA\x82";  // U+ee82
		if (a_shortName == "WaterEffects")
			return "\xEE\xB6\x82";  // U+ed82
		if (a_shortName == "WetnessEffects")
			return "\xEE\xAF\xB1";  // U+ebf1
		if (a_shortName == "Wind")
			return "\xEE\xB0\xB4";  // U+ec34
		if (a_shortName == "DeveloperTools")
			return "\xEE\xA9\xB7";  // U+ea77
		if (a_shortName == "CSEditor")
			return "\xEE\xAA\x98";  // U+ea98
		if (a_shortName == "PhysicalSky")
			return "\xEE\xAC\xB0";  // U+eb30
		if (a_shortName == "PostProcessing")
			return "\xEF\x9B\x97";  // U+f6d7
		if (a_shortName == "LightLimitFix")
			return "\xEE\xA9\x91";  // U+ea51
		return CategoryIcon(a_category);
	}
}
