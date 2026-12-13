#pragma once

#include "Buffer.h"
#include "Feature.h"
#include "LODShadowSettings.h"
#include "LODShadowUpdateBudget.h"
#include "Utils/GpuTimestamps.h"
#include "Utils/LazyShader.h"

/**
 * @brief Caches directional depth from distant terrain, object LOD, tree LOD and loaded statics.
 *
 * Ported from Open Shaders. Three orthographic maps (near, mid, far) are rebuilt a bounded
 * triangle batch per frame and cross-faded against their previous build. Before deferred
 * lighting a compute pass shades every scene-depth pixel at half resolution from the maps and
 * filters the result; the deferred Lighting pass multiplies its sun shadow by that mask. When
 * every map holds complete terrain, Lighting skips the heightmap terrain shadow.
 *
 * Map data reaches pixel shaders through the FeatureBuffer (SharedData::lodShadowsData) and
 * compute shaders through a structured buffer bound only during the mask dispatch.
 */
struct LODShadows : Feature
{
	std::string GetName() override { return "LOD Shadows"; }
	std::string GetShortName() override { return "LODShadows"; }
	std::string GetDisplayName() override { return T("feature.lod_shadows.name", "LOD Shadows"); }
	std::string_view GetCategory() const override { return FeatureCategories::kLighting; }
	std::string_view GetShaderDefineName() override { return "LOD_SHADOWS"; }
	bool HasShaderDefine(RE::BSShader::Type a_type) override { return a_type == RE::BSShader::Type::Lighting; }
	bool IsCore() const override { return true; }
	// the fork ships it on at boot despite its beta stage
	bool IsDisabledByDefault() const override { return false; }
	std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override;

	using Settings = LODShadowSettings;
	Settings settings;

	struct alignas(16) MapData
	{
		DirectX::XMFLOAT4X4 worldToClip{};
		float4 parameters{};
		float4 filter{};
		DirectX::XMFLOAT4X4 historyWorldToClip{};
		float4 history{};
	};
	static_assert(sizeof(MapData) == 176);

	/** @brief Mirrors SharedData::LODShadowsData. */
	struct alignas(16) BufferData
	{
		MapData Maps[3];
	};
	static_assert(sizeof(BufferData) == 528);

	/** @brief Returns the map data last published for the FeatureBuffer. */
	BufferData GetCommonBufferData() const { return publishedData; }

	/** @brief Loads and validates runtime settings. */
	void LoadSettings(json& a_json) override;
	/** @brief Serializes runtime settings. */
	void SaveSettings(json& a_json) override;
	/** @brief Restores defaults and invalidates cached depth. */
	void RestoreDefaultSettings() override;
	/** @brief Draws the localized feature controls. */
	void DrawSettings() override;
	bool HasDebugSection() const override { return true; }
	/** @brief Draws cache, coverage and GPU timing statistics. */
	void DrawDebugSection() override;
	/** @brief Creates the depth cache and standalone caster pipeline. */
	void SetupResources() override;
	/** @brief Recompiles the standalone caster shaders. */
	void ClearShaderCache() override;
	/** @brief Updates a bounded batch of casters and publishes completed maps. */
	void EarlyPrepass() override;
	/** @brief Filters the opaque receiver mask before deferred lighting. */
	void Prepass() override;
	/** @brief Publishes map data without a receiver mask for reflection shading. */
	void ReflectionsPrepass() override;
	/** @brief Invalidates depth when a saved game loads. */
	void GameLoaded() override;
	/** @brief Returns whether complete terrain maps can replace heightmap shadows. */
	bool ReplacesTerrainShadows() const;

private:
	static constexpr uint32_t kMapCount = 3;
	static constexpr uint32_t kDepthSlicesPerMap = 3;
	static constexpr uint32_t kDepthSliceCount = kMapCount * kDepthSlicesPerMap;
	static constexpr uint32_t kResolution = 2048;
	/** Compute slots, bound only for the mask dispatch (LODShadows.hlsli, CSHADER branch). */
	static constexpr uint32_t kComputeDepthSlot = 117;
	static constexpr uint32_t kComputeDataSlot = 118;
	/** Pixel slots read by deferred Lighting (LODShadows.hlsli, PSHADER branch). */
	static constexpr uint32_t kPixelDepthSlot = 114;
	static constexpr uint32_t kPixelMaskSlot = 116;
	static constexpr uint32_t kMaskDownsample = 2;
	static constexpr uint32_t kQueryFrames = 4;
	static constexpr std::array<float, kMapCount> kMinimumHalfExtents{ 18432.0f, 55296.0f, 165888.0f };
	static constexpr std::array<double, kMapCount> kHistoryIntervalsMs{ 600.0, 1500.0, 2500.0 };

	struct alignas(16) DrawData
	{
		DirectX::XMFLOAT4X4 worldToClip{};
		float4 uvTransform{ 1, 1, 0, 0 };
		float4 alpha{ 0, 1, 0, 0 };
		DirectX::XMFLOAT4X4 world{};
		float4 landBounds{};
	};
	static_assert(sizeof(DrawData) == 176);
	struct Caster
	{
		RE::NiPointer<RE::BSGeometry> geometry;
		winrt::com_ptr<ID3D11Buffer> vertices;
		winrt::com_ptr<ID3D11Buffer> indices;
		winrt::com_ptr<ID3D11Buffer> instances;
		winrt::com_ptr<ID3D11ShaderResourceView> texture;
		RE::NiTransform transform;
		RE::NiBound bound;
		float4 uvTransform{ 1, 1, 0, 0 };
		float alphaThreshold = 0;
		float materialAlpha = 1;
		uint64_t vertexDescriptor = 0;
		uint32_t stride = 0;
		uint32_t indexCount = 0;
		uint32_t firstIndex = 0;
		uint32_t instanceStride = 0;
		uint32_t instanceCount = 1;
		bool lodLandscape = false;
		bool nativeShadowCaster = false;
	};
	struct Map
	{
		MapData data;
		RE::NiPoint3 center{};
		RE::NiPoint3 direction{};
		float halfExtent = 0;
		float depthRange = 0;
		uint32_t slice = 0;
		uint64_t scene = 0;
		uint32_t frame = 0;
		uint32_t transitionGeneration = 0;
		double completedTimeMs = 0;
		double blendDurationMs = 0;
		double buildDurationMs = 0;
		uint64_t triangleCount = 0;
		bool valid = false;
		bool terrainValid = false;
	};
	struct Query
	{
		Util::TimestampQueryBatch batch;
		uint32_t triangles = 0;
		uint32_t frame = 0;
		bool immediateRefresh = false;
		bool budgetLimited = false;
		bool pending = false;
	};
	enum class GeometrySource
	{
		LODTerrain,
		DistantObjectOrTree,
		LoadedTerrain,
		LoadedObject
	};

	void CompileShaders();
	void Invalidate();
	void Publish();
	void CreateMaskResources(uint32_t a_width, uint32_t a_height);
	void DrawMask();
	void CollectTerrain();
	void CollectLoadedObjects(bool a_fullWalk);
	void CollectScene(bool a_refreshLoaded, bool a_fullWalk);
	void HashGeometry(RE::BSGeometry* a_geometry);
	void Collect(RE::NiAVObject* a_object, GeometrySource a_source);
	void AddCaster(RE::BSGeometry* a_geometry);
	void BeginMap(uint32_t a_index, const RE::NiPoint3& a_center, const RE::NiPoint3& a_direction);
	void UpdateMaps(const RE::NiPoint3& a_center, const RE::NiPoint3& a_direction, bool a_refreshImmediately);
	void RenderBatch(bool a_refreshImmediately);
	void CaptureDistantDepth();
	void ResolveTimings();
	float GetHistoryBlend(uint32_t a_index) const;
	void PublishCompletedMaps(bool a_refreshImmediately);
	bool NeedsUpdate(uint32_t a_index, const RE::NiPoint3& a_position, const RE::NiPoint3& a_direction) const;
	bool Intersects(const Caster& a_caster) const;
	ID3D11InputLayout* GetLayout(const Caster& a_caster);

	std::atomic_bool resetRequested{ true };
	bool ready = false;
	bool clearPending = false;
	bool distantDepthCaptured = false;
	bool wasEnabled = false;
	uint32_t framesSinceCollect = 0;
	int32_t collectedGridX = 0;
	int32_t collectedGridY = 0;
	double frameTimeMs = 0;
	double frameDurationMs = 0;
	bool maskReady = false;
	bool maskFailed = false;
	std::array<uint32_t, 2> maskDimensions{};
	uint32_t worldSpaceID = 0;
	uint32_t transitionGeneration = 0;
	uint64_t sceneHash = 0;
	uint32_t terrainGeometryCount = 0;
	uint32_t loadedTerrainGeometryCount = 0;
	bool terrainAvailable = false;
	float4 landBounds{};
	float4 pendingLandBounds{};
	std::vector<RE::NiPointer<RE::BSGeometry>> visibleGeometry;
	std::vector<Caster> casters;
	ankerl::unordered_dense::set<RE::BSGeometry*> collectedGeometry;
	/** @brief Geometry last collected for one static reference, reused until a full walk or its root changes. */
	struct LoadedRefEntry
	{
		RE::NiPointer<RE::NiAVObject> root;
		bool culled = false;
		uint64_t scanId = 0;
		std::vector<RE::NiPointer<RE::BSGeometry>> geometry;
	};
	ankerl::unordered_dense::map<RE::TESObjectREFR*, LoadedRefEntry> loadedRefCache;
	uint64_t loadedScanId = 0;
	uint32_t scansSinceFullWalk = 0;
	std::array<uint64_t, 4> sourceHashes{};
	std::array<uint32_t, 4> geometryCounts{};
	std::array<Map, kMapCount> maps;
	std::array<Map, kMapCount> previousMaps;
	std::array<Map, kMapCount> completedDepthMaps;
	Map pendingMap;
	int pendingIndex = -1;
	size_t casterIndex = 0;
	uint32_t indexOffset = 0;
	uint32_t instanceOffset = 0;
	uint32_t nextMap = 0;
	LODShadowUpdateBudget updateBudget;
	uint32_t lastDraws = 0;
	uint32_t lastTriangles = 0;
	uint32_t completedMaps = 0;
	uint32_t unsupportedCasters = 0;
	double lastUpdateMs = 0;
	double maxUpdateMs = 0;
	double lastRefreshMs = 0;
	double maxRefreshMs = 0;
	double lastFilterMs = 0;
	uint32_t lastUpdateFrame = 0;
	uint32_t lastRefreshFrame = 0;
	uint32_t lastFilterFrame = 0;
	uint64_t timingSamples = 0;
	std::array<Query, kQueryFrames> queries;
	std::array<Query, kQueryFrames> filterQueries;
	uint32_t queryCursor = 0;
	uint32_t filterQueryCursor = 0;
	uint32_t publishedValidMaps = 0;
	BufferData publishedData{};
	winrt::com_ptr<ID3D11Texture2D> depthTexture;
	winrt::com_ptr<ID3D11ShaderResourceView> depthSRV;
	std::array<winrt::com_ptr<ID3D11DepthStencilView>, kDepthSliceCount> depthViews;
	winrt::com_ptr<ID3D11RasterizerState> rasterizer;
	winrt::com_ptr<ID3D11RasterizerState> terrainRasterizer;
	winrt::com_ptr<ID3D11DepthStencilState> depthState;
	winrt::com_ptr<ID3D11SamplerState> alphaSampler;
	std::unique_ptr<ConstantBuffer> drawBuffer;
	std::unique_ptr<Buffer> mapBuffer;
	std::array<std::unique_ptr<Texture2D>, 2> maskTextures;
	std::unique_ptr<ConstantBuffer> maskBuffer;
	Util::LazyShader<ID3D11ComputeShader> maskShader;
	Util::LazyShader<ID3D11ComputeShader> filterShader;
	winrt::com_ptr<ID3D11VertexShader> vertexShader;
	winrt::com_ptr<ID3D11VertexShader> treeVertexShader;
	winrt::com_ptr<ID3D11PixelShader> alphaShader;
	winrt::com_ptr<ID3DBlob> vertexBytecode;
	winrt::com_ptr<ID3DBlob> treeBytecode;
	std::array<std::unordered_map<uint64_t, winrt::com_ptr<ID3D11InputLayout>>, 2> layouts;
};
