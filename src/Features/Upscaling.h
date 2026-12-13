#pragma once

#include "Feature.h"
#include "Upscaling/DX12SwapChain.h"
#include "Upscaling/FidelityFX.h"
#include "Upscaling/FrameGenStats.h"
#include "Upscaling/NeuralRendering.h"
#include "Upscaling/RCAS/RCAS.h"
#include "Upscaling/Streamline.h"
#include <d3d11_4.h>
#include <d3d12.h>
#include <winrt/base.h>

/**
 * @brief Provides upscaling functionality including DLSS, FSR and TAA.
 *
 * This feature handles various upscaling methods and frame generation technologies
 * to improve performance while maintaining visual quality.
 */
struct Upscaling : Feature
{
private:
	static constexpr std::string_view MOD_ID = "156952";

public:
	/** @brief Highest output frame rate Dynamic Multi-Frame Generation may be asked to target. */
	static constexpr float kDLSSGDynamicTargetFPSMax = 360.0f;
	// Feature interface
	virtual inline std::string GetName() override { return "Upscaling"; }
	virtual std::string GetDisplayName() override { return T("feature.upscaling.name", "Upscaling"); }
	virtual inline std::string GetShortName() override { return "Upscaling"; }
	virtual inline std::string GetFeatureModLink() override { return MakeNexusModURL(MOD_ID); }
	virtual inline bool IsCore() const override { return false; }
	virtual inline std::string_view GetCategory() const override { return FeatureCategories::kDisplay; }

	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.upscaling.description", "Advanced upscaling and frame generation technologies for improved performance"),
			{ T("feature.upscaling.key_feature_1", "DLSS (Deep Learning Super Sampling) support"),
				T("feature.upscaling.key_feature_2", "FSR (FidelityFX Super Resolution) support"),
				T("feature.upscaling.key_feature_3", "TAA (Temporal Anti-Aliasing) support"),
				T("feature.upscaling.key_feature_4", "Frame generation for supported systems") } };
	};

	float2 jitter = { 0, 0 };

	enum class FrameGenMethod
	{
		kNone,
		kFSR,
		kDLSSG
	};

	enum class UpscaleMethod
	{
		kNONE,
		kTAA,
		kFSR,
		kDLSS
	};

	static constexpr uint32_t kFsr4RuntimeSelectionSchemaVersion = 1;

	struct Settings
	{
		uint upscaleMethod = (uint)UpscaleMethod::kDLSS;
		uint upscaleMethodNoDLSS = (uint)UpscaleMethod::kFSR;
		uint qualityMode = 1;  // Default to Quality (1=Quality, 2=Balanced, 3=Performance, 4=Ultra Performance, 0=Native AA)
		uint frameLimitMode = 1;
		uint frameGenerationMode = 1;
		uint frameGenerationForceEnable = 0;
		bool frameGenerationAllowInMenus = false;
		bool enableDLSSFrameGen = false;
		// Generated frames per real frame (1=2x). Clamped at apply time to the
		// hardware-reported DLSSGState::numFramesToGenerateMax.
		uint dlssgFramesToGenerate = 1;
		bool dlssgDynamic = false;
		float dlssgDynamicTargetFPS = 0.0f;  // 0 = display refresh rate
		bool dlssgDisableVSync = true;
		bool dlssgWorldCameraConstants = true;
		bool dlssgHudLessCapture = false;
		// Loads the bundled MFG Unlocker (dashdogy, MIT) before Streamline starts, so DLSS-G and Multi Frame
		// Generation run on RTX 20/30/40 GPUs without a separate download. Read once at device creation.
		bool dlssgUnlocker = false;
		uint streamlineLogLevel = 0;  // 0=Off, 1=Default, 2=Verbose
		float sharpnessFSR = 0.5f;
		bool sharpnessEnabledDLSS = false;
		float sharpnessDLSS = 0.1f;
		uint presetDLSS = 0;  // 0=Default, 1=J, 2=K, 3=L, 4=M
		// DLSS Neural Rendering (NGX Feature 18). Off by default: it needs a runtime DLL the
		// player supplies.
		bool neuralRenderingEnabled = false;
		// Per-situation profiles (normal, dialogue): run, material scope and region.
		NR::Context::Profiles neuralRenderingContexts;
		NR::Tuning neuralRenderingTuning;
		bool reflexLowLatencyMode = true;
		bool reflexLowLatencyBoost = true;
		bool reflexUseMarkersToOptimize = false;
		bool reflexUseFPSLimit = false;
		float reflexFPSLimit = 60.0f;

		// Opt in to AMD's runtime FSR4 upscaler DLL on eligible AMD hardware instead of the
		// host-linked FSR3 SDK; falls back to FSR3 on any failure.
		bool fsr4RuntimeEnable = false;

		// Tracks whether fsr4RuntimeEnable has been auto-migrated for the detected adapter.
		// Defaults to current so a fresh config needs no migration; LoadSettings resets it to
		// 0 when absent from JSON so pre-existing configs run the migration once.
		uint32_t fsr4RuntimeSelectionSchemaVersion = kFsr4RuntimeSelectionSchemaVersion;
	};

	Settings settings;

	// fsr4RuntimeEnable requires a restart: CreateUpscalingTextureResources (which allocates
	// runtimeFsrDepthTexture) only runs on an upscale-method change, so a mid-session flip
	// could otherwise select the runtime provider with no typed depth texture to feed it.
	// Latched in SetupResources, after the D3D device hook has run the adapter probe and the
	// one-shot migration -- LoadSettings is too early for both.
	bool fsr4RuntimeEnableBoot = false;

	struct JitterCB
	{
		float2 jitter;
		float useWideKernel;
		float pad0;
		// Render size over display size. Passed explicitly so the upscale passes do not depend
		// on the per-frame DynamicResolutionParams, which the lock can already have forced to 1.
		float2 renderFraction;
		float2 pad1;
	};

	struct UpscalingDataCB
	{
		float2 trueSamplingDim;  // full render dim (this fork has no stereo)
		uint eyeOffsetX = 0;     // X offset into stereo source buffers; always 0 here
		uint pad0 = 0;
	};

	ConstantBuffer* jitterCB = nullptr;
	ConstantBuffer* upscalingDataCB = nullptr;

	/** @brief DLSS Neural Rendering pass, evaluated before upscaling. */
	NeuralRendering neuralRendering;

	// Runtime state
	bool isWindowed = false;
	bool lowRefreshRate = false;
	bool fidelityFXMissing = false;
	bool d3d12SwapChainActive = false;
	// Set by Main_PostProcessing when frame-generation inputs were copied; cleared after Present.
	bool frameGenerationPrepared = false;
	/**
	 * @brief Turns frame generation on or off (the Frame Generation setting) and shows a HUD notification.
	 * Live while the frame generation swap chain exists, which the game creates at startup only when frame
	 * generation was on; turning it on from a session that started with it off still needs a restart.
	 */
	void ToggleFrameGeneration();

	globals::FrameBufferCache worldCameraFrame{};
	bool worldCameraFrameValid = false;
	bool constantsUsedWorldCamera = false;

	FrameGenStats frameGenStats;

	// Timing and scaling
	double refreshRate = 0.0f;
	float2 resolutionScale = { 1.0f, 1.0f };
	LARGE_INTEGER qpf;

	// FG FPS Measurement for Overlay
	bool IsFrameGenerationDx12PathActive() const;
	bool IsFrameGenerationActive() const;
	/** @brief Returns whether settings and menu state permit preparing frame-generation inputs this frame. */
	bool ShouldPrepareFrameGeneration() const;
	/** @brief Returns the frame-generation decision made in post-processing, held until the frame is presented. */
	bool ShouldUseFrameGenerationThisFrame() const;
	bool IsUpscalingActive() const;

	// Feature interface overrides
	/** @copydoc Feature::OnBeforeInputPoll */
	void OnBeforeInputPoll() override;
	/** @brief Draws the page as tabs: Upscaling, Frame Generation, NVIDIA Reflex, Neural Rendering, Backend Diagnostics. */
	virtual void DrawSettings() override;
	/** @brief Neural Rendering settings, drawn in the Neural Rendering tab of this page. */
	void DrawNeuralRenderingSettings();
	/** @brief Restores only the Neural Rendering settings to their defaults. */
	void RestoreNeuralRenderingDefaults();
	virtual void SaveSettings(json& o_json) override;
	void WriteGameIniSettings();
	virtual void LoadSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;
	virtual void DataLoaded() override;
	/** @brief Per frame: the Neural Rendering crop and runtime selection follow the current settings. */
	virtual void Reset() override
	{
		neuralRendering.Reset(settings.neuralRenderingEnabled, settings.neuralRenderingTuning.regionOfInterest, settings.neuralRenderingTuning.regionFit,
			settings.neuralRenderingTuning.regionGroup, settings.neuralRenderingTuning.allowUnverifiedRuntime, settings.neuralRenderingTuning.runtimeVariant);
	}

	/**
	 * @brief Installs Direct3D-related hooks for device and factory creation.
	 *
	 * Loads FidelityFX support and patches the import address table (IAT) to redirect D3D11 device and DXGI factory creation functions to custom hook implementations.
	**/
	virtual void Load() override;
	virtual void PostPostLoad() override;
	virtual void SetupResources() override;

	UpscaleMethod GetUpscaleMethod() const;
	FrameGenMethod GetFrameGenMethod() const;
	bool UsesDLSSGFrameGen() const;

	/** @brief Real:generated frame ratio for the active FG backend -- the single source
	 * of truth for pacing (FrameLimiter) and reporting (PerformanceOverlay). */
	uint GetFrameGenerationMultiplier() const;

	json GetFrameGenDiagnostics();
	void CaptureWorldCamera();
	const globals::FrameBufferCache& GetConstantsCamera(bool* a_usedWorldCamera = nullptr) const;
	bool IsForeignCameraPublished() const;
	void CaptureHudLessColor();
	void RecordFrameGenPresent(double a_presentMs, UINT a_syncInterval, bool a_tearing, bool a_hudLess);
	void LogFrameGenStats();

	void CheckResources(UpscaleMethod a_upscalemethod);
	void CreateUpscalingTextureResources(UpscaleMethod a_upscalemethod);
	void DestroyUpscalingTextureResources(UpscaleMethod a_upscalemethod);

	winrt::com_ptr<ID3D11ComputeShader> encodeTexturesCS[4];          // One for each UpscaleMethod (kNONE, kTAA, kFSR, kDLSS)
	winrt::com_ptr<ID3D11ComputeShader> encodeTexturesCSDepthOutput;  // FSR: converts R24G8_TYPELESS depth to R32_FLOAT
	ID3D11ComputeShader* GetEncodeTexturesCS();

	/** @brief Which outputs an EncodeTexturesCS variant writes besides the masks. */
	enum class EncodeOutput
	{
		kMasksOnly,
		kTypedDepth
	};
	/** @brief The encoder variant for one upscale method and output set (Neural Rendering builds its guides with it). */
	ID3D11ComputeShader* GetEncodeTexturesCS(UpscaleMethod a_method, EncodeOutput a_output);
	winrt::com_ptr<ID3D11ComputeShader> encodeTexturesVariants[4][2];

	using EncodeInputViews = std::array<ID3D11ShaderResourceView*, 4>;
	/**
	 * @brief Current-frame encoder inputs (TAA mask, normals, motion, depth). Returns false if any is missing,
	 * naming the first missing one in a_missing: a null view among them silently corrupts the masks the encoder writes.
	 */
	bool GetEncodeInputs(EncodeInputViews& a_views, const char*& a_missing) const;

	winrt::com_ptr<ID3D11PixelShader> depthRefractionUpscalePS;
	ID3D11PixelShader* GetDepthRefractionUpscalePS();

	winrt::com_ptr<ID3D11PixelShader> underwaterMaskUpscalePS;
	ID3D11PixelShader* GetUnderwaterMaskUpscalePS();

	winrt::com_ptr<ID3D11VertexShader> upscaleVS;
	ID3D11VertexShader* GetUpscaleVS();

	winrt::com_ptr<ID3D11DepthStencilState> upscaleDepthStencilState;
	winrt::com_ptr<ID3D11BlendState> upscaleBlendState;
	winrt::com_ptr<ID3D11RasterizerState> upscaleRasterizerState;

	// Helper: Create a Texture2D matching source format at a given size
	static eastl::unique_ptr<Texture2D> CreateTextureFromSource(ID3D11Resource* src, uint32_t width, uint32_t height,
		bool copyBindFlags = false, bool createSRV = false, bool createUAV = false, const char* name = nullptr);

	void ConfigureTAA();
	void ConfigureUpscaling(RE::BSGraphics::State* a_state);
	void Upscale();

	// D3D11 textures
	Texture2D* reactiveMaskTexture = nullptr;
	Texture2D* transparencyCompositionMaskTexture = nullptr;
	Texture2D* motionVectorCopyTexture = nullptr;
	Texture2D* sharpenerTexture = nullptr;
	Texture2D* runtimeFsrDepthTexture = nullptr;

	virtual void ClearShaderCache() override;

	// Static instances instead of singletons
	static inline Streamline streamline;
	static inline Streamline streamlineDX12;  ///< DLSS-G frame generation
	static inline FidelityFX fidelityFX;      ///< AMD FSR frame generation
	static inline DX12SwapChain dx12SwapChain;
	static inline RCAS rcas;  ///< Standalone RCAS sharpening for DLSS

	winrt::com_ptr<ID3D11PixelShader> copyDepthToSharedBufferPS;

	float projectionPosScaleX = 0.0f;
	float projectionPosScaleY = 0.0f;

	float dynamicResolutionWidthRatio = 1.0f;
	float dynamicResolutionHeightRatio = 1.0f;

	bool previousUpscalingWasActive = false;
	bool depthUpscaleUseWideKernel = false;

	/** @brief Copies depth and motion vectors for frame generation; returns false if its shaders or shared buffers are unavailable. */
	bool CopySharedD3D12Resources();
	void PostDisplay();
	void PerformUpscaling();
	void UpscaleDepth();

	/**
	 * @brief Applies RCAS sharpening to the main render target after DLSS upscaling.
	 *
	 * Runs in HDR space before tonemapping. Only called when DLSS is active and sharpness > 0.
	 */
	void ApplySharpening();

	static void TimerSleepQPC(int64_t targetQPC, int64_t frequency);

	void FrameLimiter();

	static double GetRefreshRate(HWND a_window);

	// Unified interface methods - external code should use these instead of direct access
	void LoadUpscalingSDKs();  // Loads all SDKs at once

	/** @brief How the bundled MFG Unlocker ended up this session. */
	enum class FrameGenUnlockerState
	{
		kNotRequested,
		kLoaded,
		kAlreadyInstalled,
		kMissing,
		kFailed
	};
	FrameGenUnlockerState frameGenUnlockerState = FrameGenUnlockerState::kNotRequested;

	/**
	 * @brief Loads the bundled MFG Unlocker when the player asked for it on an NVIDIA adapter.
	 * @details Must run before Streamline loads nvngx_dlssg, so it is called just ahead of LoadUpscalingSDKs. A copy the
	 * player installed beside SkyrimSE.exe already holds the unlocker's per-process mutex; then nothing is loaded.
	 */
	void LoadFrameGenUnlocker(const DXGI_ADAPTER_DESC& a_adapterDesc);
	HANDLE GetFrameLatencyWaitableObject() const;

	// Backend interface methods
	bool IsBackendInitialized() const;
	void CheckBackendFeatures(IDXGIAdapter* adapter);
	void UpgradeBackendInterface(void** ppInterface);
	void SetBackendD3DDevice(ID3D11Device* device);
	void PostBackendDevice();

	// Module availability methods
	bool HasFrameGenModule() const;

	// Proxy interface methods
	void SetProxyD3D11Device(ID3D11Device* device);
	void SetProxyD3D11DeviceContext(ID3D11DeviceContext* context);
	void CreateProxySwapChain(IDXGIAdapter* adapter, DXGI_SWAP_CHAIN_DESC swapChainDesc);
	void CreateProxySwapChainDirect(IDXGIAdapter* adapter, DXGI_SWAP_CHAIN_DESC swapChainDesc);
	void CreateProxyInterop();
	IDXGISwapChain* GetProxySwapChain();

	using BlurResources = DX12SwapChain::BlurResources;

	// Get all D3D11 resources needed for background blur when D3D12 swap chain is active
	BlurResources GetBlurResources() const;

private:
	/** @brief Upscaling tab: method, preset, sharpness and DLSS model. */
	void DrawUpscalingSettings();
	/** @brief Frame Generation tab, with its statistics. */
	void DrawFrameGenerationSettings();
	/** @brief NVIDIA Reflex tab; only drawn when the adapter supports Reflex. */
	/** @brief The bundled MFG Unlocker toggle and what it did this session. */
	void DrawFrameGenUnlockerSettings();
	void DrawReflexSettings();
	/** @brief Backend Diagnostics tab: Streamline logging, DLL versions and the seam probe. */
	void DrawBackendDiagnostics();

	struct Main_UpdateJitter
	{
		static void thunk(RE::BSGraphics::State* a_state);
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct MenuManagerDrawInterfaceStartHook
	{
		static void thunk(int64_t a1);
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct Main_PostProcessing
	{
		static void thunk(RE::ImageSpaceManager* a_this, uint32_t a3, RE::RENDER_TARGET a_target, void* a_4, bool a_5);
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct Main_RenderPrecipitation
	{
		static void thunk();
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct BSFaceGenManager_UpdatePendingCustomizationTextures
	{
		static void thunk();
		static inline REL::Relocation<decltype(thunk)> func;
	};
};
