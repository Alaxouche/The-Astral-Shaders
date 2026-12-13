#include "FeatureBuffer.h"

#include <array>

#include "Features/CloudShadows.h"
#include "Features/DynamicCubemaps.h"
#include "Features/Effects11.h"
#include "Features/ExponentialHeightFog.h"
#include "Features/ExtendedMaterials.h"
#include "Features/ExtendedTranslucency.h"
#include "Features/GrassCollision.h"
#include "Features/GrassLighting.h"
#include "Features/HairBacklighting.h"
#include "Features/HairSpecular.h"
#include "Features/HorizonFix.h"
#include "Features/IBL.h"
#include "Features/LODBlending.h"
#include "Features/LODShadows.h"
#include "Features/LightLimitFix.h"
#include "Features/LinearLighting.h"
#include "Features/MeshQuality.h"
#include "Features/NightEye.h"
#include "Features/PhysicalSky.h"
#include "Features/ProceduralLightning.h"
#include "Features/AtmosphericOptics.h"
#include "Features/FoliageLighting.h"
#include "Features/LivingWindows.h"
#include "Features/Wind/Wind.h"
#include "Features/ProceduralNightSky.h"
#include "Features/RadianceCascades.h"
#include "Features/RealRain.h"
#include "Features/RainRunoff.h"
#include "Features/Seasons.h"
#include "Features/Skin.h"
#include "Features/SnowCover.h"
#include "Features/Skylighting.h"
#include "Features/TerrainBlending.h"
#include "Features/TerrainShadows.h"
#include "Features/TerrainVariation.h"
#include "Features/VanillaFresnel.h"
#include "Features/ViewAtmosphere.h"
#include "Features/VolumetricLighting.h"
#include "Features/WaterCustomization.h"
#include "Features/WaterEffects.h"
#include "Features/EyeShading.h"
#include "Features/WetnessEffects.h"
#include "State.h"
#include "TruePBR.h"

template <class... Ts>
std::pair<unsigned char*, size_t> _GetFeatureBufferData(Ts... feat_datas)
{
	// The packed size is a compile-time constant, so reuse one aligned, thread-local buffer
	// instead of allocating/freeing every UpdateSharedData call. The returned pointer is
	// non-owning and must NOT be deleted by the caller.
	constexpr size_t totalSize = (... + sizeof(Ts));
	alignas(16) static thread_local std::array<unsigned char, totalSize> storage;
	size_t offset = 0;

	([&] {
		*reinterpret_cast<decltype(feat_datas)*>(storage.data() + offset) = feat_datas;
		offset += sizeof(decltype(feat_datas));
	}(),
		...);

	return std::make_pair(storage.data(), storage.size());
}

std::pair<unsigned char*, size_t> GetFeatureBufferData(bool a_inWorld)
{
	// The shared buffer is a hand-written mirror of SharedData.hlsli: if any struct's size drifts,
	// every struct after it is read at the wrong offset by every shader, which looks like the whole
	// world breaking and is unaffected by turning features off. Report the sizes once so a mismatch
	// can be seen rather than guessed at.
	static std::once_flag reportOnce;
	std::call_once(reportOnce, [] {
		logger::info("[FeatureBuffer] tail struct sizes: SnowCover {}, PhysicalSky {}, LivingWindows {}, Seasons {}, LightningFlash {}, IceCover {}",
			sizeof(SnowCover::PerFrame),
			sizeof(PhysicalSky::CbData),
			sizeof(LivingWindows::GPUSettings),
			sizeof(Seasons::GPUSettings),
			sizeof(ProceduralLightning::FlashSettings),
			sizeof(IceCover::PerFrame));
	});

	return _GetFeatureBufferData(
		globals::features::grassLighting.settings,
		globals::features::extendedMaterials.settings,
		globals::features::dynamicCubemaps.GetCommonBufferData(),
		globals::features::terrainShadows.GetCommonBufferData(),
		globals::features::lightLimitFix.GetCommonBufferData(),
		globals::features::wetnessEffects.GetCommonBufferData(),
		globals::features::skylighting.GetCommonBufferData(a_inWorld),
		globals::features::cloudShadows.GetCommonBufferData(),
		globals::features::lodBlending.settings,
		globals::features::hairSpecular.settings,
		globals::features::terrainVariation.settings,
		globals::features::ibl.GetCommonBufferData(),
		globals::features::extendedTranslucency.GetCommonBufferData(),
		globals::features::linearLighting.GetCommonBufferData(),
		globals::features::effects11.GetCommonBufferData(),
		globals::features::terrainBlending.GetCommonBufferData(),
		globals::features::exponentialHeightFog.GetCommonBufferData(),
		globals::features::truePBR.settings,
		globals::features::skin.GetCommonBufferData(),
		globals::features::vanillaFresnel.settings,
		globals::features::snowCover.GetCommonBufferData(a_inWorld),
		globals::features::volumetricLighting.GetCommonBufferData(),
		globals::features::horizonFix.GetCommonBufferData(),
		globals::features::hairBacklighting.settings,
		globals::features::realRain.GetCommonBufferData(),
		globals::features::nightEye.GetCommonBufferData(),
		globals::features::proceduralNightSky.GetCommonBufferData(),
		globals::state->GetFireColorBufferData(),
		globals::features::physicalSky.cbData,
		globals::features::viewAtmosphere.settings,
		globals::features::waterCustomization.GetCommonBufferData(),
		globals::features::livingWindows.GetCommonBufferData(),  // fork: Living Windows, Seasons, the lightning flash, then Ice Cover
		globals::features::seasons.GetCommonBufferData(),
		globals::features::proceduralLightning.GetCommonBufferData(),
		globals::features::snowCover.ice.GetCommonBufferData(),
		globals::features::wind.GetCommonBufferData(),  // Open Shaders foliage group after the fork tail
		globals::features::grassCollision.GetCommonBufferData(),
		globals::features::foliageLighting.GetCommonBufferData(),  // after Grass Collision, as in SharedData.hlsli
		globals::features::rainRunoff.GetCommonBufferData(),  // fork: Rain Runoff
		globals::features::eyeShading.GetCommonBufferData(),  // Bottle's Eye Shading, Water Effects and Radiance Cascades, last
		globals::features::waterEffects.GetCommonBufferData(),
		globals::features::meshQuality.GetCommonBufferData(),  // Bottle 33f8aa830, kept after Bottle removed it
		globals::features::radianceCascades.GetCommonBufferData(),
		globals::features::lodShadows.GetCommonBufferData(),  // fork: LOD Shadows
		globals::features::atmosphericOptics.GetCommonBufferData());  // PR #3303 Atmospheric Optics, last
}
