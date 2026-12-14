#pragma once

#include "Feature.h"

/**
 * @brief GPU-driven rendering of static world geometry: instanced drawing of repeated statics.
 *
 * The frame is bound by the main thread's draw submission (Scene::CPU World), not by the GPU.
 * Most static draws repeat a mesh already drawn in the frame, so drawing each repeated mesh once,
 * instanced, removes most of the per-draw CPU work.
 *
 * Instancing (Instancing.cpp). In the main world pass, BSBatchRenderer::RenderBatches draws one
 * technique group at a time and calls RenderPassImmediately once per pass. Eligible passes (see
 * IsInstanceable) are held back there instead of drawn, grouped by InstanceKey, and drawn when
 * RenderBatches returns. Opaque and alpha-tested passes of one technique do not depend on their
 * order, so only overdraw changes. A group of at least MinInstances goes through the engine once,
 * for its first pass: the engine and every hook on its path (Community Shaders' included) set the
 * technique, material, PerGeometry constants and pixel shader for that pass. At its DrawIndexed,
 * the draw is replaced by DrawIndexedInstanced with the GPU_INSTANCED variant of the Lighting
 * vertex shader. That variant reads each instance's camera-relative World and PreviousWorld from a
 * structured buffer, built from the engine's posAdjust with the engine's own float operations so
 * every instance reaches the depth the engine's draw would (instance 0 keeps the engine's
 * constants). Per-instance values the
 * pixel shader would read from PerGeometry (distance-based LOD fades of envmap and specular) come
 * from the first pass.
 * A group whose draw shows per-draw feature data (Tree Wind bend, Living Windows glass, actor data,
 * the Detail Maps variant) is drawn pass by pass and its mesh is not batched again. The lite pixel
 * shader variant is swapped for the full one, which is correct for every instance.
 * The instanced vertex shaders are compiled outside the shader cache on a worker thread, with the
 * defines the cache uses for the engine's vertex shader plus GPU_INSTANCED; a group whose variant
 * is not ready yet is drawn pass by pass.
 *
 * Measurement (Debug section). Counts, per frame,
 * the Lighting-shader draws of plain static triangle shapes and groups them by batch key, built
 * in nested levels so each level's repeat count shows what splits batches:
 *  1. the renderer data (vertex and index buffers), which every clone of one model shares;
 *  2. + the technique (pass enum: shader permutation and light count), the diffuse and normal
 *     textures, the shader property flags and the bound colour and depth targets;
 *  3. + the material object (the engine shares one material between identical copies);
 *  4. + the pixel shader bound for the draw (Community Shaders picks a lite or Detail Maps
 *     variant per draw);
 *  5. + the per-draw permutation data (PerShader b4) as uploaded for the draw: Tree Wind,
 *     Living Windows and other features write per-draw values there.
 * Level 5 is the strict key: what an instanced draw could merge without per-instance feature
 * data. Transforms stay out of every level: they become instance data. The per-geometry point
 * lights are not in the key: with Light Limit Fix the Lighting shader takes point lights from
 * its clusters and compiles the per-geometry light loop out, so only the technique's light count
 * differs. The strict key without the technique measures what that count splits (the shader
 * descriptors that are actually compiled stay in the permutation data).
 *
 * The key is started in BSLightingShader::SetupGeometry and finished at the engine's state
 * flush before the draw (BSGraphics::SetDirtyStates, after State::Draw has uploaded the
 * permutation data). A key whose flush never comes is finished at the next SetupGeometry with
 * the data as it stands and counted as unflushed.
 *
 * The CPU cost of a Lighting draw is the time between two consecutive Lighting SetupGeometry
 * calls, kept when under kMaxDrawGapUs: it covers the engine's setup, every hook on the path
 * (Community Shaders' included) and the draw call. Repeats times that cost bounds the main
 * thread time instancing could save, before the cost of the instance data.
 *
 * Keys hold raw pointers: a mesh freed and another loaded at the same address within one window
 * would merge, which only matters while moving. Nothing in the game changes. Counting runs for
 * kWindowFrames frames when started from the Debug section and costs nothing otherwise.
 */
struct GpuDrivenStatics : Feature
{
	virtual inline std::string GetName() override { return "GPU-Driven Statics"; }
	virtual std::string GetDisplayName() override { return T("feature.gpu_driven_statics.name", "GPU-Driven Statics"); }
	virtual inline std::string GetShortName() override { return "GpuDrivenStatics"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kDisplay; }
	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return {
			T("feature.gpu_driven_statics.description", "Draws repeated static meshes as instanced batches to cut the main thread's draw submission cost."),
			{ T("feature.gpu_driven_statics.key_feature_1", "One instanced draw per repeated static mesh in the main world pass"),
				T("feature.gpu_driven_statics.key_feature_2", "Measures per frame how many draws could be merged and what splits them") }
		};
	}

	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;

	/** @brief Installs the batch renderer and draw hooks after every feature's PostPostLoad, so the pass hook sees passes before Fur Shells and Interior Sun do. */
	virtual void DataLoaded() override;

	struct Settings
	{
		bool Instancing = true;     // Draw repeated static meshes instanced in the main world pass
		bool DepthPrepass = true;   // Also in the engine's depth prepass, where copies share far more (no lights, no normal map)
		bool SunShadows = true;     // Also in the sun shadow cascades, where the far cascade is the largest draw cost
		uint32_t MinInstances = 2;  // Smallest group drawn instanced; smaller groups are drawn pass by pass
	} settings;

	/** @brief True while the engine's depth prepass (Main::RenderDepth) is submitting; set by its hook. */
	bool inDepthPrepass = false;
	/** @brief True while the engine renders a sun shadow cascade (BSShadowLight::RenderMap for the directional light); set by its hook. */
	bool inSunShadowMap = false;

	/**
	 * @brief Holds an eligible pass back from RenderBatches to draw it with its group later.
	 * @return True when the pass was held back; false when it must be drawn now.
	 */
	bool DeferPass(RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags);

	/** @brief Draws the held-back passes, instanced where groups allow. Called when RenderBatches returns. */
	void FlushDeferredPasses();

	/**
	 * @brief Replaces the armed group's DrawIndexed with one instanced draw.
	 * @return True when the instanced draw was issued; false to let the engine's draw through.
	 */
	bool DrawArmedGroup(ID3D11DeviceContext* a_context, UINT a_indexCount, UINT a_startIndex, INT a_baseVertex);

	/**
	 * @brief Starts the key of one Lighting draw while a window is running.
	 * Called from BSLightingShader::SetupGeometry before the engine's setup, on the render thread.
	 */
	void OnLightingSetupGeometry(const RE::BSRenderPass* a_pass);

	/**
	 * @brief Finishes the pending key with the state the draw will use.
	 * Called from BSGraphics::SetDirtyStates after State::Draw, for draws only (not dispatches).
	 */
	void OnDrawStateFlush();

	/** @brief Context Unmap hook: checks the engine's PerGeometry World of an armed group against the instance rows. */
	void OnConstantUnmap(ID3D11Resource* a_resource);

	/** @brief Frames counted per window: about 10 s at 60 fps. */
	static constexpr uint32_t kWindowFrames = 600;
	/** @brief Rows shown in the most-repeated list. */
	static constexpr size_t kTopGroups = 20;
	/** @brief Longer gaps between two Lighting draws hold other work and are not counted as draw cost. */
	static constexpr double kMaxDrawGapUs = 100.0;

private:
	/** @brief What every pass of one instanced draw must share. Packed with no padding: hashed as raw bytes. */
	struct InstanceKey
	{
		const void* mesh = nullptr;      // BSGraphics::TriShape
		const void* shader = nullptr;    // BSShader
		const void* material = nullptr;  // BSShaderMaterial
		const void* diffuse = nullptr;   // NiSourceTexture
		const void* normal = nullptr;    // NiSourceTexture
		uint64_t flags = 0;              // BSShaderProperty::flags
		uint64_t lights = 0;             // hash of every light on the pass (Light Limit Fix strict lights and shadow mask)
		uint64_t emission = 0;           // hash of the property's emissive colour and multiplier (EmitColor)
		uint32_t technique = 0;
		uint32_t renderFlags = 0;
		uint32_t alphaTest = 0;
		uint32_t triangles = 0;  // BSTriShape triangle count: a plugin that picks a LOD level per instance writes it there

		bool operator==(const InstanceKey&) const = default;
	};
	static_assert(sizeof(InstanceKey) == 80);

	struct InstanceKeyHash
	{
		using is_avalanching = void;
		uint64_t operator()(const InstanceKey& a_key) const noexcept { return ankerl::unordered_dense::detail::wyhash::hash(&a_key, sizeof(a_key)); }
	};

	struct DeferredPass
	{
		RE::BSRenderPass* pass;
		uint32_t technique;
		bool alphaTest;
		uint32_t renderFlags;
		uint64_t keyHash;
		InstanceKey key;
		uint32_t order;  // position in RenderBatches, kept within a group
	};

	/** @brief One instance's camera-relative World and PreviousWorld rows, as the engine builds them. Mirrors GpuInstancing.hlsli. */
	struct alignas(16) GpuInstance
	{
		float4 world[3];
		float4 previousWorld[3];
	};
	static_assert(sizeof(GpuInstance) == 96);

	/** @brief The group whose first pass is being drawn through the engine. */
	struct ArmedGroup
	{
		bool active = false;
		bool drawn = false;     // the instanced draw was issued
		bool rejected = false;  // per-draw feature data seen: never batch this key again
		uint32_t base = 0;      // first instance in the instance buffer
		uint32_t count = 0;
		bool checkPending = false;  // compare the engine's PerGeometry transform with expected at its upload
		bool previousIsWorld = false;  // the engine gave the first pass PreviousWorld = World: every instance gets the same
		bool verified = false;         // the first pass's PerGeometry upload was seen and checked
		bool transformsSafe = false;   // that upload had PreviousWorld = World and the World instance 0 would get
		bool utility = false;          // a depth-only group (prepass or sun shadow map): Utility shader, 4x4 World and no PreviousWorld
		bool sunShadow = false;        // a sun shadow cascade group: the shadow map descriptor flags are allowed
		std::array<float, 24> expected{};  // World then PreviousWorld rows instance 0 would get; Utility: the 4x4 World
	};

	/** @brief Counts of the instancing path for one frame. */
	struct InstancingStats
	{
		uint32_t deferred = 0;        // passes held back
		uint32_t solo = 0;            // passes drawn at once: their key had too few copies last frame to instance
		uint32_t groups = 0;          // groups drawn instanced
		uint32_t instanced = 0;       // passes drawn by those groups
		uint32_t fallback = 0;        // passes of groups drawn pass by pass because the variant was not ready or refused
		uint32_t rejectedKeys = 0;    // keys refused for per-draw feature data
		uint32_t prepassGroups = 0;     // of the instanced draws, those of the depth prepass
		uint32_t prepassInstanced = 0;  // passes those prepass draws covered
		uint32_t shadowGroups = 0;      // of the instanced draws, those of the sun shadow cascades
		uint32_t shadowInstanced = 0;   // passes those shadow draws covered
	};

	bool IsInstanceable(const RE::BSRenderPass* a_pass, uint32_t a_technique) const;
	static InstanceKey MakeInstanceKey(const RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags);
	/** @brief Writes the camera-relative World and PreviousWorld of every pass of a group into a_out. */
	static void WriteInstances(const DeferredPass* a_group, uint32_t a_count, GpuInstance* a_out);
	bool EnsureInstanceBuffer(uint32_t a_instances);
	/** @brief The GPU_INSTANCED vertex shader for a vertex descriptor; starts its compile and returns null until ready. */
	ID3D11VertexShader* GetInstancedVertexShader(RE::BSShader* a_shader, uint32_t a_vertexDescriptor);
	void DrawPass(const DeferredPass& a_pass);

	bool hooksInstalled = false;
	bool flushing = false;

	std::vector<DeferredPass> deferredPasses;
	std::vector<GpuInstance> instanceScratch;
	ArmedGroup armed;
	uint64_t transformChecks = 0;      // armed groups whose engine transform was compared
	uint64_t transformMismatches = 0;  // of those, transforms not bit-identical to the instance rows
	ankerl::unordered_dense::set<uint64_t> rejectedKeys;  // InstanceKey hashes refused for per-draw feature data
	// Instanceable passes per InstanceKey hash, this frame and the last. Copies of a mesh stay on screen from one
	// frame to the next, so a key with too few copies last frame is drawn at once instead of held back.
	ankerl::unordered_dense::map<uint64_t, uint32_t> keyCounts;
	ankerl::unordered_dense::map<uint64_t, uint32_t> lastKeyCounts;

	winrt::com_ptr<ID3D11Buffer> instanceBuffer;
	winrt::com_ptr<ID3D11ShaderResourceView> instanceView;
	winrt::com_ptr<ID3D11Buffer> batchConstants;
	uint32_t instanceCapacity = 0;
	uint32_t instanceWriteOffset = 0;  // next free instance this frame; the buffer is written front to back, discarded once per frame
	uint32_t instanceFrame = UINT32_MAX;
	bool noOverwriteSupported = false;  // D3D11.1 MapNoOverwriteOnDynamicBufferSRV

	struct InstancedShader
	{
		std::atomic<bool> ready = false;
		std::atomic<bool> failed = false;
		winrt::com_ptr<ID3D11VertexShader> shader;
	};
	// Touched on the render thread only; a worker fills an entry's shader, then sets ready.
	ankerl::unordered_dense::map<uint64_t, std::unique_ptr<InstancedShader>> instancedShaders;  // by shader type << 32 | vertex descriptor

	InstancingStats frameStats;      // the frame being drawn
	InstancingStats lastFrameStats;  // the previous frame, shown in the Debug section
	uint32_t statsFrame = UINT32_MAX;

	/** @brief Levels of the batch key; see the struct comment. */
	enum Level : uint32_t
	{
		kMesh,
		kPass,
		kMaterial,
		kPixelShader,
		kStrict,
		kLevelCount
	};

	/** @brief The strict batch key. Packed with no padding: hashed as raw bytes. */
	struct BatchKey
	{
		const void* mesh = nullptr;         // BSGraphics::TriShape, shared by clones of one model
		const void* diffuse = nullptr;      // NiSourceTexture
		const void* normal = nullptr;       // NiSourceTexture
		uint64_t flags = 0;                 // BSShaderProperty::flags
		uint32_t technique = 0;             // BSRenderPass::passEnum
		uint32_t colorTarget = 0;           // RendererShadowState renderTargets[0]
		uint32_t depthTarget = 0;           // RendererShadowState depthStencil
		uint32_t pad = 0;
		const void* material = nullptr;     // BSShaderMaterial
		const void* pixelShader = nullptr;  // ID3D11PixelShader bound for the draw
		uint64_t permutation = 0;           // hash of State::permutationData

		bool operator==(const BatchKey&) const = default;
	};
	static_assert(sizeof(BatchKey) == 72);

	/** @brief Bytes of BatchKey that make up each level; the members are ordered by level. */
	static constexpr size_t kLevelBytes[kLevelCount] = {
		sizeof(const void*),
		offsetof(BatchKey, material),
		offsetof(BatchKey, pixelShader),
		offsetof(BatchKey, permutation),
		sizeof(BatchKey),
	};

	struct BatchKeyHash
	{
		using is_avalanching = void;
		uint64_t operator()(const BatchKey& a_key) const noexcept { return ankerl::unordered_dense::detail::wyhash::hash(&a_key, sizeof(a_key)); }
	};

	/** @brief A strict key over the whole window: total draws and what to show for it. */
	struct Group
	{
		uint64_t draws = 0;
		uint32_t frames = 0;        // frames in which the key was drawn at least twice
		RE::BSFixedString shape;    // geometry name at the first draw
		RE::BSFixedString texture;  // diffuse texture path at the first draw
		uint32_t technique = 0;
	};

	/** @brief Totals of one colour target over the window. */
	struct TargetTotals
	{
		uint64_t staticDraws = 0;
		uint64_t strictRepeats = 0;
	};

	/** @brief Totals over the window; per-frame values are these divided by frames. */
	struct Totals
	{
		uint32_t frames = 0;
		uint64_t lightingDraws = 0;           // every Lighting-shader draw
		uint64_t staticDraws = 0;             // plain BSTriShape, no skin, renderer data present
		uint64_t repeats[kLevelCount] = {};   // static draws whose key at that level was already drawn this frame
		uint64_t anyTechniqueRepeats = 0;     // strict repeats when the technique is left out (light count only)
		uint64_t consecutive = 0;             // static draws with the same strict key as the static draw just before
		uint64_t groups = 0;                  // distinct strict keys, summed over frames
		uint64_t drawsInGroups4 = 0;          // static draws whose strict key was drawn 4 times or more in their frame
		uint64_t drawsInGroups16 = 0;         // same, 16 times or more
		uint64_t instancedDraws4 = 0;         // draws left if every strict key drawn 4 times or more became one draw
		uint32_t maxStaticDraws = 0;          // most static draws in one frame
		uint64_t unflushed = 0;               // keys finished without a state flush
		uint64_t detailMapDraws = 0;          // static draws bound to the Detail Maps pixel shader variant
		uint64_t treeBendDraws = 0;           // static draws with Tree Wind's per-tree bend data
		uint64_t livingWindowDraws = 0;       // static draws with a Living Windows glass bound
		uint64_t costTicks = 0;               // summed gaps between consecutive Lighting draws
		uint64_t costSamples = 0;
	};

	/** @brief Starts a new window, dropping the previous results. */
	void StartCounting();
	/** @brief Finishes the frame being counted when the engine frame counter moved on. */
	void CheckFrame();
	/** @brief Counts the pending key at every level. */
	void Commit();
	/** @brief Folds the frame being counted into the totals; stops after kWindowFrames frames. */
	void FinishFrame();
	/** @brief Sorts the window's groups into topGroups. */
	void BuildTopGroups();

	bool counting = false;
	uint32_t countedFrame = UINT32_MAX;  // State::frameCount of the frame being counted
	uint32_t frameStaticDraws = 0;

	// The key started by the last SetupGeometry, until its state flush
	bool pending = false;
	BatchKey pendingKey{};
	const RE::BSGeometry* pendingGeometry = nullptr;  // alive until its draw; read only for a new group's names

	BatchKey previousKey{};
	bool hasPreviousKey = false;
	int64_t previousSetupTicks = 0;
	int64_t ticksPerSecond = 0;

	ankerl::unordered_dense::set<uint64_t> frameLevelKeys[kStrict];  // hashes of levels below strict
	ankerl::unordered_dense::set<uint64_t> frameAnyTechniqueKeys;    // hashes of strict keys with the technique zeroed
	ankerl::unordered_dense::map<BatchKey, uint32_t, BatchKeyHash> frameKeys;
	ankerl::unordered_dense::map<BatchKey, Group, BatchKeyHash> windowGroups;
	ankerl::unordered_dense::map<uint32_t, TargetTotals> targets;
	std::vector<const Group*> topGroups;

	Totals totals;
};
