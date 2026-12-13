#pragma once

#include <DirectXMath.h>

#include "Buffer.h"
#include "RE/B/BSShadowDirectionalLight.h"
#include "Utils/VersionedRelocation.h"

#define ALBEDO RE::RENDER_TARGETS::kINDIRECT
#define SPECULAR RE::RENDER_TARGETS::kINDIRECT_DOWNSCALED
#define REFLECTANCE RE::RENDER_TARGETS::kRAWINDIRECT
#define NORMALROUGHNESS RE::RENDER_TARGETS::kRAWINDIRECT_DOWNSCALED
#define MASKS RE::RENDER_TARGETS::kRAWINDIRECT_PREVIOUS
#define MASKS2 RE::RENDER_TARGETS::kRAWINDIRECT_PREVIOUS_DOWNSCALED

class Deferred
{
public:
	/** @brief Gets the singleton instance. */
	static Deferred* GetSingleton()
	{
		static Deferred singleton;
		return &singleton;
	}

	struct alignas(16) DirectionalShadowLightData
	{
		float4x4 ShadowProj[2];
		float4x4 InvShadowProj[2];
		float2 EndSplitDistances;
		float2 StartSplitDistances;
		float DistantEndSplit;
		uint pad0[3];
		float4x4 DistantShadowProj;
	};
	STATIC_ASSERT_ALIGNAS_16(DirectionalShadowLightData);
	static_assert(sizeof(DirectionalShadowLightData) == 5 * sizeof(float4x4) + 2 * sizeof(float4));

	/** @brief Creates render targets, samplers, and the directional shadow structured buffer. */
	void SetupResources();

	/** @brief Runs feature reflection prepasses with render targets unbound. */
	void ReflectionsPrepasses();

	/** @brief Runs early feature prepasses and uploads shadow light data after shadow map rendering. */
	void EarlyPrepasses();

	/** @brief Begins deferred rendering by binding GBuffer targets and overriding blend states. */
	void StartDeferred();

	/** @brief Replaces engine blend states with deferred-compatible variants for GBuffer output. */
	void OverrideBlendStates();

	/** @brief Restores original forward blend states after deferred pass completes. */
	void ResetBlendStates();

	/** @brief Dispatches the deferred composite compute shader and post-deferred feature passes. */
	void DeferredPasses();

	/** @brief Debug view modes for the deferred composite (developer only). */
	enum class DebugView : uint
	{
		Off = 0,
		Albedo,
		Reflectance,
		Normal,
		Roughness,
		Mask,
		Diffuse,
		Specular,
		IndirectLight,
		Reflections,
		DynamicCubemaps,
		DiffuseLighting,
		AmbientOcclusion,
		Count
	};

	/** @brief Draws the developer-only deferred debug view selector. */
	void DrawSettings();

	/** @brief Ends deferred rendering, restores forward targets, and triggers DeferredPasses. */
	void EndDeferred();

	/** @brief Runs feature prepasses between StartDeferred and geometry rendering. */
	void PrepassPasses();

	/** @brief Releases cached composite compute shaders, forcing recompilation on next use. */
	void ClearShaderCache();

	/**
	 * @brief Gets or compiles the exterior deferred composite compute shader.
	 * @return Cached or freshly compiled compute shader with feature-dependent defines.
	 */
	ID3D11ComputeShader* GetComputeMainComposite();

	/**
	 * @brief Gets or compiles the interior deferred composite compute shader.
	 * @return Cached or freshly compiled compute shader with INTERIOR and feature-dependent defines.
	 */
	ID3D11ComputeShader* GetComputeMainCompositeInterior();

	/**
	 * @brief Uploads directional shadow parameters from BSShadowDirectionalLight to the t98 structured buffer.
	 *
	 * Reads cascade splits and world-to-shadow projections. Called during EarlyPrepasses
	 * once shadow maps have been rendered.
	 */
	void CopyShadowLightData();

	/**
	 * @brief Binds the deferred Masks (y: sun shadow) and Masks2 (y: material category) targets to PS t58/t59
	 * for a forward hair draw, so its blended edges reuse the shadow the deferred hair pass computed.
	 *
	 * Called after BSLightingShader::SetupGeometry; does nothing unless Sun-Lit Hair is on and the draw is
	 * forward hair in the world. Landscape Seams also uses t58/t59 but only on landscape draws, which save and restore them.
	 */
	void BindForwardHairMasks();

	/** @brief Retains the engine's directional shadow array for later medium passes. */
	void CaptureDirectionalShadowMap();

	/** @brief Returns the directional shadow array only with current-frame cascade data; in a sunlit interior without a shadow mask pass, the cascade depth itself. */
	ID3D11ShaderResourceView* GetDirectionalShadowMap() const;

	ID3D11BlendState* deferredBlendStates[7][2][13][2];
	ID3D11BlendState* forwardBlendStates[7][2][13][2];

	RE::RENDER_TARGET forwardRenderTargets[4];

	ID3D11ComputeShader* mainCompositeCS = nullptr;
	ID3D11ComputeShader* mainCompositeInteriorCS = nullptr;
	bool postWaterHookInstalled = false;

	// Directional shadow structured buffer (t98): cascade splits and projections.
	Buffer* directionalShadowLights = nullptr;

	// Deferred composite debug view (developer only). 0 = off; compiled into the
	// composite shader only when a non-zero mode is selected.
	DebugView debugView = DebugView::Off;

	struct alignas(16) DebugViewCB
	{
		uint mode;
		float3 pad;
	};
	STATIC_ASSERT_ALIGNAS_16(DebugViewCB);
	ConstantBuffer* debugViewCB = nullptr;

	bool deferredPass = false;

	/// Set once DeferredPasses copies the finished opaque depth, cleared at frame start.
	/// Util::GetCurrentSceneDepthSRV returns that final depth while set.
	bool sceneDepthFinal = false;

	ID3D11SamplerState* linearSampler = nullptr;
	ID3D11SamplerState* pointSampler = nullptr;

private:
	winrt::com_ptr<ID3D11ShaderResourceView> directionalShadowMap;
	uint32_t directionalShadowMapFrame = UINT32_MAX;
	uint32_t directionalShadowDataFrame = UINT32_MAX;

	template <typename T>
	void SetShadowCascadeParameters(T& lightData, DirectionalShadowLightData& dd, const RE::BSShadowDirectionalLight& sun);

public:
	struct Hooks
	{
		struct PostWater_SetCamera
		{
			static void thunk(void* graphicsState, RE::NiCamera* camera, uint32_t flags);
			static inline REL::Relocation<decltype(thunk)> func;
		};
		static void InstallPostWaterHook();
		struct Main_RenderShadowMaps
		{
			static void thunk();
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Main_RenderWorld
		{
			static void thunk(bool a1);
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Main_RenderWorld_Start
		{
			static void thunk(RE::BSBatchRenderer* This, uint32_t StartRange, uint32_t EndRanges, uint32_t RenderFlags, int GeometryGroup);
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Main_RenderWorld_BlendedDecals
		{
			static void thunk(RE::BSShaderAccumulator* This, uint32_t RenderFlags);
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct BSCubeMapCamera_RenderCubemap
		{
			static void thunk(RE::NiAVObject* camera, int a2, bool a3, bool a4, bool a5);
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Main_RenderFirstPersonView
		{
			static void thunk(bool a1, bool a2);
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Renderer_ResetState
		{
			static void thunk(void* This);
			static inline REL::Relocation<decltype(thunk)> func;
		};

		/** @brief Per light type CPU cost of the engine's shadow-map submission (rows under "Scene::"), always on, unlike Frame Annotations. */
		template <int Kind>
		struct ShadowLight_RenderShadowmaps
		{
			static void thunk(RE::BSShadowLight* light, void* a2);
			static inline REL::Relocation<decltype(thunk)> func;
		};

		/**
		 * @brief Splits the sun's shadow-map submission into one "Scene::CPU Sun Cascade N" row per cascade and a
		 * "Scene::CPU Sun Volumetric Shadow Map" row for the volumetric-lighting pass, so the CSV shows which map issues the draws.
		 */
		struct ShadowLight_RenderMap
		{
			static void thunk(RE::BSShadowLight* light, RE::BSShadowLight::ShadowmapDescriptor* descriptor, std::uint32_t* count, std::uint32_t flags);
			static inline REL::Relocation<decltype(thunk)> func;
			static constexpr std::uint32_t kVolumetricPass = 0x100;
		};

		/**
		 * @brief CPU cost of scene-graph culling per culler type ("Scene::CPU Culling ..."). Process1 recurses per
		 * object, so only the outermost call on a thread is timed.
		 */
		template <int Kind>
		struct CullingProcess_Process1
		{
			static void thunk(RE::NiCullingProcess* culler, RE::NiAVObject* object, std::int32_t arg);
			static inline REL::Relocation<decltype(thunk)> func;
		};

		/** @brief Installs all deferred rendering hooks into the game's vtables and call sites. */
		static void Install()
		{
			InstallPostWaterHook();
			stl::write_vfunc<0x35, BSCubeMapCamera_RenderCubemap>(RE::VTABLE_BSCubeMapCamera[0]);
			stl::write_vfunc<0x16, CullingProcess_Process1<0>>(RE::VTABLE_BSCullingProcess[0]);
			stl::write_vfunc<0x16, CullingProcess_Process1<1>>(RE::VTABLE_BSParabolicCullingProcess[0]);
			stl::write_vfunc<0x16, CullingProcess_Process1<2>>(RE::VTABLE_BSGeometryListCullingProcess[0]);
			stl::write_vfunc<0xA, ShadowLight_RenderShadowmaps<0>>(RE::VTABLE_BSShadowDirectionalLight[0]);
			stl::write_vfunc<0xA, ShadowLight_RenderShadowmaps<1>>(RE::VTABLE_BSShadowFrustumLight[0]);
			stl::write_vfunc<0xA, ShadowLight_RenderShadowmaps<2>>(RE::VTABLE_BSShadowParabolicLight[0]);
			if (!REL::Module::IsVR())
				stl::detour_thunk<ShadowLight_RenderMap>(REL::RelocationID(100820, 107604));

			stl::write_thunk_call<Main_RenderShadowMaps>(REL::RelocationID(35560, 36559).address() + Util::VersionedRelocation::Select(0x2EC, 0x2EC, 0x30A));

			stl::write_thunk_call<Main_RenderWorld>(REL::RelocationID(35560, 36559).address() + Util::VersionedRelocation::Select(0x831, 0x841, 0x85E));
			stl::write_thunk_call<Main_RenderWorld_Start>(REL::RelocationID(99938, 106583).address() + REL::Relocate(0x8E, 0x84));
			stl::write_thunk_call<Main_RenderWorld_BlendedDecals>(REL::RelocationID(99938, 106583).address() + REL::Relocate(0x319, 0x308));

			stl::write_thunk_call<Main_RenderFirstPersonView>(REL::RelocationID(35560, 36559).address() + Util::VersionedRelocation::Select(0x944, 0x954, 0x971));

			stl::detour_thunk<Renderer_ResetState>(REL::RelocationID(75570, 77371));

			logger::info("[Deferred] Installed hooks");
		}
	};
};
