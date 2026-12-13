#include "Features/GpuDrivenStatics.h"

#include "Globals.h"
#include "GpuPass.h"
#include "ShaderCache.h"
#include "State.h"
#include "Utils/D3D.h"

namespace
{
	// Vertex shader slots of the GPU_INSTANCED variant; mirrored in GpuDrivenStatics/GpuInstancing.hlsli.
	// The Lighting vertex shader binds t111-t124, t127, b0-b6, b8-b10, b12 and b13 elsewhere.
	constexpr UINT kInstanceBufferSlot = 125;
	constexpr UINT kBatchConstantSlot = 7;

	constexpr uint32_t kMinInstanceCapacity = 16384;

	using Flag = RE::BSShaderProperty::EShaderPropertyFlag;

	// Property flags whose vertex shader reads PerGeometry data that is not a transform, or whose
	// draws carry per-draw data: projected UVs, tree animation, LOD objects (LOD Blending), skinning,
	// refraction and eye reflections. Decals are excluded too: they rely on draw order over the
	// surface below them. Model-space normal maps are lit in the object's own space (Lighting.hlsl
	// uses the sampled normal as is): the engine hands the pixel shader a DirLightDirection rotated
	// into each object's model space, so every instance would take the first pass's light direction.
	constexpr uint64_t kExcludedFlags =
		static_cast<uint64_t>(Flag::kModelSpaceNormals) |
		static_cast<uint64_t>(Flag::kSkinned) | static_cast<uint64_t>(Flag::kTempRefraction) | static_cast<uint64_t>(Flag::kRefraction) |
		static_cast<uint64_t>(Flag::kRefractionFalloff) | static_cast<uint64_t>(Flag::kEyeReflect) | static_cast<uint64_t>(Flag::kProjectedUV) |
		static_cast<uint64_t>(Flag::kMultipleTextures) | static_cast<uint64_t>(Flag::kLODObjects) | static_cast<uint64_t>(Flag::kHDLODObjects) |
		static_cast<uint64_t>(Flag::kTreeAnim) | static_cast<uint64_t>(Flag::kDecal) | static_cast<uint64_t>(Flag::kDynamicDecal);

	bool IsInstanceableMaterial(RE::BSShaderMaterial::Feature a_feature)
	{
		using Feature = RE::BSShaderMaterial::Feature;
		switch (a_feature) {
		case Feature::kDefault:
		case Feature::kEnvironmentMap:
		case Feature::kGlowMap:
		case Feature::kParallax:
		case Feature::kParallaxOcc:
			return true;
		default:
			return false;
		}
	}

	struct BSBatchRenderer_RenderPassImmediately
	{
		static void thunk(RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags)
		{
			auto& feature = globals::features::gpuDrivenStatics;
			if (!feature.DeferPass(a_pass, a_technique, a_alphaTest, a_renderFlags))
				func(a_pass, a_technique, a_alphaTest, a_renderFlags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct Main_RenderDepth
	{
		static void thunk(bool a1, bool a2)
		{
			// Engine depth prepass submission, every hook on its draws included. Profiling only: the prepass
			// depth feeds the shadow mask, Terrain Blending, Screen Space Shadows and HiZ, so every pass stays in it.
			CS_CPU_COUNTER("Scene::CPU Depth Prepass");
			func(a1, a2);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct BSBatchRenderer_RenderBatches
	{
		static bool thunk(void* a_renderer, uint32_t* a_currentPass, uint32_t* a_bucketIndex, void* a_passIndexList, uint32_t a_renderFlags)
		{
			const bool result = func(a_renderer, a_currentPass, a_bucketIndex, a_passIndexList, a_renderFlags);
			globals::features::gpuDrivenStatics.FlushDeferredPasses();
			return result;
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct ID3D11DeviceContext_DrawIndexed
	{
		static void thunk(ID3D11DeviceContext* a_context, UINT a_indexCount, UINT a_startIndexLocation, INT a_baseVertexLocation)
		{
			if (!globals::features::gpuDrivenStatics.DrawArmedGroup(a_context, a_indexCount, a_startIndexLocation, a_baseVertexLocation))
				func(a_context, a_indexCount, a_startIndexLocation, a_baseVertexLocation);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct ID3D11DeviceContext_Unmap
	{
		static void thunk(ID3D11DeviceContext* a_context, ID3D11Resource* a_resource, UINT a_subresource)
		{
			globals::features::gpuDrivenStatics.OnConstantUnmap(a_resource);
			func(a_context, a_resource, a_subresource);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

void GpuDrivenStatics::DataLoaded()
{
	if (hooksInstalled || REL::Module::IsVR())
		return;

	stl::write_thunk_call<BSBatchRenderer_RenderPassImmediately>(REL::RelocationID(100852, 107642).address() + REL::Relocate(0x29E, 0x28F));
	stl::detour_thunk<BSBatchRenderer_RenderBatches>(REL::RelocationID(100852, 107642));
	if (!BSBatchRenderer_RenderBatches::func.address()) {
		logger::warn("[GPU-Driven Statics] RenderBatches hook failed; instancing stays off");
		return;
	}
	stl::detour_thunk<Main_RenderDepth>(REL::RelocationID(100421, 107139));
	stl::detour_vfunc<12, ID3D11DeviceContext_DrawIndexed>(globals::d3d::context);
	stl::detour_vfunc<15, ID3D11DeviceContext_Unmap>(globals::d3d::context);

	D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
	if (SUCCEEDED(globals::d3d::device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options))))
		noOverwriteSupported = options.MapNoOverwriteOnDynamicBufferSRV;

	hooksInstalled = true;
	logger::info("[GPU-Driven Statics] Installed instancing hooks (no-overwrite instance uploads: {})", noOverwriteSupported);
}

bool GpuDrivenStatics::IsInstanceable(const RE::BSRenderPass* a_pass, uint32_t) const
{
	auto* state = globals::state;
	if (!state->inWorld || (state->permutationData.ExtraShaderDescriptor & static_cast<uint32_t>(State::ExtraShaderDescriptors::IsReflections)) != 0)
		return false;
	if (!a_pass || !a_pass->shader || a_pass->shader->shaderType.get() != RE::BSShader::Type::Lighting)
		return false;
	if (globals::game::shadowState->GetRuntimeData().renderTargets[0] != RE::RENDER_TARGETS::kMAIN)
		return false;

	auto* geometry = a_pass->geometry;
	if (!geometry || geometry->GetType().get() != RE::BSGeometry::Type::kTriShape)
		return false;
	const auto& geometryData = geometry->GetGeometryRuntimeData();
	if (geometryData.skinInstance || !geometryData.rendererData)
		return false;
	if (auto* alpha = geometryData.alphaProperty.get(); alpha && alpha->GetAlphaBlending())
		return false;

	auto* property = a_pass->shaderProperty;
	if (!property || property->alpha < 1.0f || (property->flags.underlying() & kExcludedFlags) != 0)
		return false;
	if (auto* fadeNode = property->fadeNode; fadeNode && fadeNode->GetRuntimeData().currentFade < 1.0f)
		return false;
	auto* material = property->material;
	return material && IsInstanceableMaterial(material->GetFeature());
}

GpuDrivenStatics::InstanceKey GpuDrivenStatics::MakeInstanceKey(const RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags)
{
	InstanceKey key{};
	key.mesh = a_pass->geometry->GetGeometryRuntimeData().rendererData;
	key.shader = a_pass->shader;
	auto* property = a_pass->shaderProperty;
	key.flags = property->flags.underlying();
	auto* material = static_cast<RE::BSLightingShaderMaterialBase*>(property->material);
	key.material = material;
	key.diffuse = material->diffuseTexture.get();
	key.normal = material->normalTexture.get();
	key.technique = a_technique;
	key.renderFlags = a_renderFlags;
	key.alphaTest = a_alphaTest ? 1u : 0u;
	key.triangles = static_cast<RE::BSTriShape*>(a_pass->geometry)->GetTrishapeRuntimeData().triangleCount;

	// The instanced draw takes the first pass's pixel constants for the whole group, so every per-object input to them
	// is part of the key. Light Limit Fix builds the strict lights and the shadow mask from the pass's lights
	// (sceneLights[1..numLights]): interiors light copies of one mesh with different candles and fires, and grouping them
	// lit every copy with the first one's lights, which flashed as the first copy changed from frame to frame.
	if (a_pass->numLights > 1 && a_pass->sceneLights)
		key.lights = ankerl::unordered_dense::detail::wyhash::hash(a_pass->sceneLights + 1, sizeof(RE::BSLight*) * (a_pass->numLights - 1)) ^ a_pass->numShadowLights;
	const auto* lighting = static_cast<const RE::BSLightingShaderProperty*>(property);
	if (lighting->emissiveColor) {
		const float emission[4] = { lighting->emissiveColor->red, lighting->emissiveColor->green, lighting->emissiveColor->blue, lighting->emissiveMult };
		key.emission = ankerl::unordered_dense::detail::wyhash::hash(emission, sizeof(emission));
	}
	return key;
}

bool GpuDrivenStatics::DeferPass(RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags)
{
	if (!settings.Instancing || !hooksInstalled || flushing || !loaded)
		return false;

	if (const uint32_t frame = globals::state->frameCount; frame != statsFrame) {
		lastFrameStats = frameStats;
		frameStats = {};
		statsFrame = frame;
		std::swap(keyCounts, lastKeyCounts);
		keyCounts.clear();
	}

	if (!IsInstanceable(a_pass, a_technique))
		return false;

	const InstanceKey key = MakeInstanceKey(a_pass, a_technique, a_alphaTest, a_renderFlags);
	const uint64_t hash = InstanceKeyHash{}(key);
	if (rejectedKeys.contains(hash))
		return false;

	// Holding a pass back costs a copy, the flush's sort and a second touch of its data, and breaks the engine's
	// order: keys that could not form a group last frame are drawn now. Counted either way, so a key whose copies
	// come into view groups again from the next frame; keys not seen last frame are held back as before.
	++keyCounts[hash];
	if (const auto seen = lastKeyCounts.find(hash); seen != lastKeyCounts.end() && seen->second < std::max(settings.MinInstances, 2u)) {
		frameStats.solo++;
		return false;
	}

	deferredPasses.push_back({ a_pass, a_technique, a_alphaTest, a_renderFlags, hash, key, static_cast<uint32_t>(deferredPasses.size()) });
	frameStats.deferred++;
	return true;
}

void GpuDrivenStatics::DrawPass(const DeferredPass& a_pass)
{
	BSBatchRenderer_RenderPassImmediately::func(a_pass.pass, a_pass.technique, a_pass.alphaTest, a_pass.renderFlags);
}

void GpuDrivenStatics::WriteInstances(const DeferredPass* a_group, uint32_t a_count, GpuInstance* a_out)
{
	// The engine's camera-relative World, row r = (s R[r][0..2], t[r] - posAdjust[r]), built with the
	// same single-precision operations so every instance lands on the exact depth the engine's own draw
	// (and any earlier depth pass of the same mesh) produces; a matrix composed on the GPU is off by
	// a rounding step and z-fights.
	const auto write = [](const RE::NiTransform& a_transform, const RE::NiPoint3& a_posAdjust, float4* a_rows) {
		const auto& rotate = a_transform.rotate.entry;
		const float scale = a_transform.scale;
		const float translate[3] = { a_transform.translate.x - a_posAdjust.x, a_transform.translate.y - a_posAdjust.y, a_transform.translate.z - a_posAdjust.z };
		for (int r = 0; r < 3; ++r)
			a_rows[r] = { rotate[r][0] * scale, rotate[r][1] * scale, rotate[r][2] * scale, translate[r] };
	};

	auto& shadowState = globals::game::shadowState->GetRuntimeData();
	const RE::NiPoint3 posAdjust = shadowState.posAdjust.getEye();
	const RE::NiPoint3 previousPosAdjust = shadowState.previousPosAdjust.getEye();
	for (uint32_t i = 0; i < a_count; ++i) {
		const auto* geometry = a_group[i].pass->geometry;
		write(geometry->world, posAdjust, a_out[i].world);
		write(geometry->previousWorld, previousPosAdjust, a_out[i].previousWorld);
	}
}

bool GpuDrivenStatics::EnsureInstanceBuffer(uint32_t a_instances)
{
	auto* device = globals::d3d::device;
	if (!batchConstants) {
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = 16;
		desc.Usage = D3D11_USAGE_DYNAMIC;
		desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(device->CreateBuffer(&desc, nullptr, batchConstants.put())))
			return false;
		Util::SetResourceName(batchConstants.get(), "GpuDrivenStatics::BatchConstants");
	}
	if (a_instances <= instanceCapacity)
		return true;

	const uint32_t capacity = std::max({ a_instances, instanceCapacity * 2, kMinInstanceCapacity });
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = capacity * sizeof(GpuInstance);
	desc.Usage = D3D11_USAGE_DYNAMIC;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	desc.StructureByteStride = sizeof(GpuInstance);
	winrt::com_ptr<ID3D11Buffer> buffer;
	if (FAILED(device->CreateBuffer(&desc, nullptr, buffer.put())))
		return false;

	D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
	viewDesc.Format = DXGI_FORMAT_UNKNOWN;
	viewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
	viewDesc.Buffer.FirstElement = 0;
	viewDesc.Buffer.NumElements = capacity;
	winrt::com_ptr<ID3D11ShaderResourceView> view;
	if (FAILED(device->CreateShaderResourceView(buffer.get(), &viewDesc, view.put())))
		return false;

	Util::SetResourceName(buffer.get(), "GpuDrivenStatics::Instances");
	Util::SetResourceName(view.get(), "GpuDrivenStatics::Instances SRV");
	instanceBuffer = std::move(buffer);
	instanceView = std::move(view);
	instanceCapacity = capacity;
	instanceWriteOffset = capacity;  // the next write discards
	return true;
}

void GpuDrivenStatics::FlushDeferredPasses()
{
	if (deferredPasses.empty())
		return;
	flushing = true;

	// Groups of one key, technique by technique so the engine switches technique as little as possible;
	// within a group, the order RenderBatches gave.
	std::sort(deferredPasses.begin(), deferredPasses.end(), [](const DeferredPass& a, const DeferredPass& b) {
		if (a.technique != b.technique)
			return a.technique < b.technique;
		if (a.keyHash != b.keyHash)
			return a.keyHash < b.keyHash;
		return a.order < b.order;
	});

	const uint32_t minInstances = std::max(settings.MinInstances, 2u);
	const size_t passCount = deferredPasses.size();
	const auto groupEnd = [&](size_t a_begin) {
		size_t end = a_begin + 1;
		while (end < passCount && deferredPasses[end].keyHash == deferredPasses[a_begin].keyHash && deferredPasses[end].key == deferredPasses[a_begin].key)
			++end;
		return end;
	};

	uint32_t needed = 0;
	for (size_t begin = 0; begin < passCount;) {
		const size_t end = groupEnd(begin);
		if (end - begin >= minInstances)
			needed += static_cast<uint32_t>(end - begin);
		begin = end;
	}

	// Upload every group's instances at once, after the previous flushes of this frame.
	uint32_t base = 0;
	bool uploaded = false;
	auto* context = globals::d3d::context;
	if (needed && EnsureInstanceBuffer(needed)) {
		const uint32_t frame = globals::state->frameCount;
		const bool append = noOverwriteSupported && frame == instanceFrame && instanceWriteOffset + needed <= instanceCapacity;
		base = append ? instanceWriteOffset : 0;
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (SUCCEEDED(context->Map(instanceBuffer.get(), 0, append ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
			auto* out = static_cast<GpuInstance*>(mapped.pData) + base;
			uint32_t written = 0;
			for (size_t begin = 0; begin < passCount;) {
				const size_t end = groupEnd(begin);
				const auto count = static_cast<uint32_t>(end - begin);
				if (count >= minInstances) {
					WriteInstances(&deferredPasses[begin], count, out + written);
					written += count;
				}
				begin = end;
			}
			context->Unmap(instanceBuffer.get(), 0);
			instanceWriteOffset = base + needed;
			instanceFrame = frame;
			uploaded = true;
		}
	}

	uint32_t next = base;
	for (size_t begin = 0; begin < passCount;) {
		const size_t end = groupEnd(begin);
		const auto count = static_cast<uint32_t>(end - begin);
		if (count < minInstances || !uploaded) {
			for (size_t i = begin; i < end; ++i)
				DrawPass(deferredPasses[i]);
			begin = end;
			continue;
		}

		armed = { true, false, false, next, count };
		armed.checkPending = true;
		GpuInstance expected{};
		WriteInstances(&deferredPasses[begin], 1, &expected);
		std::memcpy(armed.expected.data(), &expected, sizeof(armed.expected));
		DrawPass(deferredPasses[begin]);
		const ArmedGroup result = armed;
		armed = {};
		next += count;

		if (result.drawn) {
			frameStats.groups++;
			frameStats.instanced += count;
		} else {
			for (size_t i = begin + 1; i < end; ++i)
				DrawPass(deferredPasses[i]);
			frameStats.fallback += count;
			if (result.rejected && rejectedKeys.insert(deferredPasses[begin].keyHash).second)
				frameStats.rejectedKeys++;
		}
		begin = end;
	}

	deferredPasses.clear();
	flushing = false;
}

ID3D11VertexShader* GpuDrivenStatics::GetInstancedVertexShader(RE::BSShader* a_shader, uint32_t a_vertexDescriptor)
{
	auto& entry = instancedShaders[a_vertexDescriptor];
	if (entry)
		return entry->ready.load(std::memory_order_acquire) ? entry->shader.get() : nullptr;

	entry = std::make_unique<InstancedShader>();

	// The defines the shader cache compiles the engine's vertex shader with, plus GPU_INSTANCED, so the
	// variant's outputs match the pixel shader the engine binds.
	std::vector<std::pair<std::string, std::optional<std::string>>> defines;
	defines.emplace_back("VSHADER", std::nullopt);
	if (auto userDefines = globals::state->GetDefines())
		for (const auto& [name, value] : *userDefines)
			defines.emplace_back(name, value);
	for (const auto& [name, value] : SIE::ShaderCache::GetTechniqueDefines(*a_shader, a_vertexDescriptor))
		defines.emplace_back(name, value ? std::optional<std::string>(value) : std::nullopt);
	defines.emplace_back("GPU_INSTANCED", std::nullopt);

	auto* target = entry.get();
	std::thread([target, defines = std::move(defines), a_vertexDescriptor]() {
		std::vector<std::pair<const char*, const char*>> macros;
		macros.reserve(defines.size());
		for (const auto& [name, value] : defines)
			macros.emplace_back(name.c_str(), value ? value->c_str() : nullptr);
		auto* shader = static_cast<ID3D11VertexShader*>(Util::CompileShader(L"Data\\Shaders\\Lighting.hlsl", macros, "vs_5_0"));
		if (shader) {
			target->shader.attach(shader);
			Util::SetResourceName(shader, "GpuDrivenStatics::InstancedVS");
			target->ready.store(true, std::memory_order_release);
		} else {
			target->failed.store(true, std::memory_order_release);
			logger::warn("[GPU-Driven Statics] Instanced vertex shader {:08X} failed to compile; its groups are drawn pass by pass", a_vertexDescriptor);
		}
	}).detach();
	return nullptr;
}

void GpuDrivenStatics::OnConstantUnmap(ID3D11Resource* a_resource)
{
	// The engine writes the first pass's PerGeometry constants into the mapped vertex buffer and unmaps
	// it inside SetupGeometry; until then the data pointer is valid. Compare World and PreviousWorld bit
	// for bit with the rows the instances get, which must match or the instances z-fight.
	if (!armed.checkPending || !a_resource)
		return;
	auto* shadowState = globals::game::shadowState;
	auto* vertexShader = *globals::game::currentVertexShader;
	if (!vertexShader)
		return;
	const auto& group = shadowState->GetVSConstantGroup(RE::BSGraphics::ConstantGroupLevel::PerGeometry);
	if (!group.buffer || !group.data || reinterpret_cast<ID3D11Resource*>(group.buffer) != a_resource)
		return;
	armed.checkPending = false;

	const auto* data = static_cast<const float*>(group.data);
	const float* engineWorld = data + vertexShader->constantTable[0];
	const float* enginePrevious = data + vertexShader->constantTable[1];
	const float* ourWorld = armed.expected.data();
	const float* ourPrevious = armed.expected.data() + 12;
	// For geometry it does not track as moving, the engine sends PreviousWorld = World bit for bit, while
	// geometry->previousWorld can hold a stale transform. Instances of one key are copies of one static mesh,
	// so they follow the first pass: the vertex shader then reuses World as PreviousWorld for every instance.
	armed.previousIsWorld = std::memcmp(engineWorld, enginePrevious, 12 * sizeof(float)) == 0;
	const bool worldMatches = std::memcmp(engineWorld, ourWorld, 12 * sizeof(float)) == 0;
	const bool previousMatches = armed.previousIsWorld || std::memcmp(enginePrevious, ourPrevious, 12 * sizeof(float)) == 0;
	// Only a group whose first pass the engine treats as untracked is instanced. A tracked first pass would hand
	// every other instance its geometry->previousWorld, which is stale on untracked copies: wrong motion vectors
	// make the upscaler pull history from elsewhere on screen (white or smeared meshes as the camera turns).
	armed.verified = true;
	armed.transformsSafe = armed.previousIsWorld && worldMatches;
	transformChecks++;
	if (worldMatches && previousMatches)
		return;
	transformMismatches++;
	if (transformMismatches <= 8) {
		const auto rows = [](const float* a_values) {
			return std::format("[{:08X} {:08X} {:08X} {:08X} | {:08X} {:08X} {:08X} {:08X} | {:08X} {:08X} {:08X} {:08X}]",
				std::bit_cast<uint32_t>(a_values[0]), std::bit_cast<uint32_t>(a_values[1]), std::bit_cast<uint32_t>(a_values[2]), std::bit_cast<uint32_t>(a_values[3]),
				std::bit_cast<uint32_t>(a_values[4]), std::bit_cast<uint32_t>(a_values[5]), std::bit_cast<uint32_t>(a_values[6]), std::bit_cast<uint32_t>(a_values[7]),
				std::bit_cast<uint32_t>(a_values[8]), std::bit_cast<uint32_t>(a_values[9]), std::bit_cast<uint32_t>(a_values[10]), std::bit_cast<uint32_t>(a_values[11]));
		};
		logger::warn("[GPU-Driven Statics] Instance transform differs from the engine's (World {}, PreviousWorld {}): engine World {} ours {}; engine PreviousWorld {} ours {}",
			worldMatches ? "same" : "differs", previousMatches ? "same" : "differs",
			rows(engineWorld), rows(ourWorld), rows(enginePrevious), rows(ourPrevious));
	}
}

bool GpuDrivenStatics::DrawArmedGroup(ID3D11DeviceContext* a_context, UINT a_indexCount, UINT a_startIndex, INT a_baseVertex)
{
	if (!armed.active || armed.drawn || armed.rejected || a_context != globals::d3d::context)
		return false;
	// Unchecked or unsafe transforms: this group is drawn pass by pass this time, the key stays eligible.
	if (!armed.verified || !armed.transformsSafe)
		return false;

	auto* state = globals::state;
	auto* shader = state->currentShader;
	if (!shader || shader->shaderType.get() != RE::BSShader::Type::Lighting)
		return false;

	// Per-draw feature data would be drawn the first pass's way on every instance.
	const auto& permutation = state->permutationData;
	auto& variant = state->lightingVariant;
	if ((permutation.ExtraShaderDescriptor & static_cast<uint32_t>(State::ExtraShaderDescriptors::TreeBend)) != 0 ||
		permutation.LivingWindowBound.w != 0.0f ||
		(variant.detail && variant.bound == variant.detail)) {
		armed.rejected = true;
		return false;
	}

	auto* vertexShader = GetInstancedVertexShader(shader, state->modifiedVertexDescriptor);
	if (!vertexShader)
		return false;

	D3D11_MAPPED_SUBRESOURCE mapped{};
	if (FAILED(a_context->Map(batchConstants.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		return false;
	const uint32_t constants[4] = { armed.base, armed.count, armed.previousIsWorld ? 1u : 0u, 0 };
	std::memcpy(mapped.pData, constants, sizeof(constants));
	a_context->Unmap(batchConstants.get(), 0);

	// The lite pixel shader leaves out snow and wetness the first pass did not need; the full one is right for every instance.
	ID3D11PixelShader* restorePixelShader = nullptr;
	if (variant.lite && variant.bound == variant.lite && variant.full) {
		a_context->PSSetShader(variant.full, nullptr, 0);
		restorePixelShader = variant.lite;
	}

	winrt::com_ptr<ID3D11VertexShader> engineVertexShader;
	a_context->VSGetShader(engineVertexShader.put(), nullptr, nullptr);
	// b7 is shared with other vertex shaders (Particle's RainCopy reads 0 on the engine's rain draw), so it is restored
	winrt::com_ptr<ID3D11Buffer> previousConstants;
	a_context->VSGetConstantBuffers(kBatchConstantSlot, 1, previousConstants.put());

	ID3D11ShaderResourceView* view = instanceView.get();
	ID3D11Buffer* constantsBuffer = batchConstants.get();
	a_context->VSSetShader(vertexShader, nullptr, 0);
	a_context->VSSetShaderResources(kInstanceBufferSlot, 1, &view);
	a_context->VSSetConstantBuffers(kBatchConstantSlot, 1, &constantsBuffer);
	a_context->DrawIndexedInstanced(a_indexCount, armed.count, a_startIndex, a_baseVertex, 0);
	a_context->VSSetShader(engineVertexShader.get(), nullptr, 0);
	ID3D11Buffer* restoredConstants = previousConstants.get();
	a_context->VSSetConstantBuffers(kBatchConstantSlot, 1, &restoredConstants);
	if (restorePixelShader)
		a_context->PSSetShader(restorePixelShader, nullptr, 0);

	armed.drawn = true;
	return true;
}
