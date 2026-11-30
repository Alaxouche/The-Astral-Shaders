#include "Features/Wind.h"

#include "Globals.h"
#include "GpuPass.h"
#include "ShaderCache.h"
#include "State.h"

#include "RE/B/BSLeafAnimNode.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <string>

namespace
{
	static_assert(kTreeWindSpringFieldCount == WindSettingsLimits::kGrassWindSpringQualityRangeCount);
	constexpr uint32_t kAllTreeWindFields = (1u << kTreeWindSpringFieldCount) - 1u;
	// Lighting/Utility VS bindings, mirrored in Wind/TreeWindSpring.hlsli. Tree Wind keeps b3 and t120.
	constexpr UINT kTreeVertexConstantBufferSlot = 8;
	constexpr UINT kTreeResponseSlot = 111;
	constexpr UINT kTreePreviousResponseSlot = 114;
	constexpr UINT kTreeTransientSlot = 121;
	constexpr UINT kTreePreviousTransientSlot = 124;
	constexpr UINT kTreeSamplerSlot = 14;
	constexpr UINT kPermutationSlot = 4;
	static_assert(kTreePreviousTransientSlot + kTreeWindSpringFieldCount <= D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT);
	static_assert(kTreePreviousResponseSlot + kTreeWindSpringFieldCount <= kTreeTransientSlot - 1, "t120 belongs to Tree Wind");
	constexpr std::array<std::string_view, kTreeWindSpringFieldCount> kRingResourceNames{ "Near", "Mid", "Far" };

	// Default per-tree response (Open Shaders' TreeWindPatcher defaults, used for every tree without per-tree JSON).
	constexpr float kTreeUpperBendRange = 100.0f;
	constexpr float kTreeMaximumDisplacementPercent = 3.0f;
	constexpr float kTreeBendSensitivity = 1.0f;
	constexpr float kTreeLeafSensitivity = 1.0f;
	constexpr float kTreeTransientWindInfluence = 2.01f;
	constexpr float kTreeLeafTransientWindInfluence = 5.0f;
	constexpr float kTreeLeafTransientFlutterMaximum = 20.0f;
	constexpr float kTreeTransientMaximumBendMultiplier = 2.5f;

	void UnbindTreeVertexFields(ID3D11DeviceContext* a_context)
	{
		std::array<ID3D11ShaderResourceView*, kTreeWindSpringFieldCount * 2> nullSrvs{};
		a_context->VSSetShaderResources(kTreeResponseSlot, static_cast<UINT>(nullSrvs.size()), nullSrvs.data());
		a_context->VSSetShaderResources(kTreeTransientSlot, static_cast<UINT>(nullSrvs.size()), nullSrvs.data());
	}

	std::unique_ptr<Texture2D> CreateRingTexture(uint32_t a_textureSize, uint32_t a_arraySize, DXGI_FORMAT a_format, const std::string& a_name)
	{
		D3D11_TEXTURE2D_DESC textureDesc{
			.Width = a_textureSize,
			.Height = a_textureSize,
			.MipLevels = 1,
			.ArraySize = a_arraySize,
			.Format = a_format,
			.SampleDesc = { .Count = 1 },
			.Usage = D3D11_USAGE_DEFAULT,
			.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS
		};
		auto texture = std::make_unique<Texture2D>(textureDesc, a_name.c_str());
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = a_format;
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
		uavDesc.Format = a_format;
		if (a_arraySize > 1) {
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
			srvDesc.Texture2DArray = { .MostDetailedMip = 0, .MipLevels = 1, .FirstArraySlice = 0, .ArraySize = a_arraySize };
			uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
			uavDesc.Texture2DArray = { .MipSlice = 0, .FirstArraySlice = 0, .ArraySize = a_arraySize };
		} else {
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srvDesc.Texture2D = { .MostDetailedMip = 0, .MipLevels = 1 };
			uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
			uavDesc.Texture2D = { .MipSlice = 0 };
		}
		texture->CreateSRV(srvDesc);
		texture->CreateUAV(uavDesc);
		const float clearValue[4]{};
		globals::d3d::context->ClearUnorderedAccessViewFloat(texture->uav.get(), clearValue);
		return texture;
	}

	void ClearTransientTextures(ID3D11DeviceContext* a_context, const TreeWindState::TexturePair& a_response, const TreeWindState::TexturePair& a_velocity)
	{
		constexpr float zero[4]{};
		for (uint32_t index = 0; index < a_response.size(); ++index) {
			a_context->ClearUnorderedAccessViewFloat(a_response[index]->uav.get(), zero);
			a_context->ClearUnorderedAccessViewFloat(a_velocity[index]->uav.get(), zero);
		}
	}

	void DispatchRing(ID3D11DeviceContext* a_context, UINT a_groups, UINT a_depth, uint32_t a_ring)
	{
		switch (a_ring) {
		case 0:
			{
				CS_GPU_PASS("Wind::TreeWindSpringNearUpdate");
				a_context->Dispatch(a_groups, a_groups, a_depth);
				break;
			}
		case 1:
			{
				CS_GPU_PASS("Wind::TreeWindSpringMidUpdate");
				a_context->Dispatch(a_groups, a_groups, a_depth);
				break;
			}
		default:
			{
				CS_GPU_PASS("Wind::TreeWindSpringFarUpdate");
				a_context->Dispatch(a_groups, a_groups, a_depth);
				break;
			}
		}
	}

	bool IsTreeGeometry(const RE::BSGeometry* a_geometry)
	{
		const char* name = a_geometry->name.c_str();
		if (!name)
			return false;
		if (std::strcmp(name, "trunk") == 0 || std::strncmp(name, "OS_TRUNK", 8) == 0)
			return true;
		return std::strcmp(name, "leaves") == 0 && netimmerse_cast<RE::BSLeafAnimNode*>(a_geometry->parent);
	}

	bool SupportsTreeBend(RE::BSShader::Type a_type, uint32_t a_vertexDescriptor)
	{
		if (a_type == RE::BSShader::Type::Lighting) {
			using Techniques = SIE::ShaderCache::LightingShaderTechniques;
			const auto technique = static_cast<Techniques>(0x3F & (a_vertexDescriptor >> 24));
			return technique != Techniques::LODObjects && technique != Techniques::LODObjectHD &&
			       technique != Techniques::LODLand && technique != Techniques::LODLandNoise;
		}
		return (a_vertexDescriptor & static_cast<uint32_t>(SIE::ShaderCache::UtilityShaderFlags::LodObject)) == 0;
	}

	template <RE::BSShader::Type Type>
	struct SetupGeometry
	{
		static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, uint32_t a_renderFlags)
		{
			auto& wind = globals::features::wind;
			if (wind.loaded)
				wind.SetupTreeDraw(a_pass, Type);
			func(a_shader, a_pass, a_renderFlags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

void Wind::InstallTreeHooks()
{
	stl::write_vfunc<0x6, SetupGeometry<RE::BSShader::Type::Lighting>>(RE::VTABLE_BSLightingShader[0]);
	stl::write_vfunc<0x6, SetupGeometry<RE::BSShader::Type::Utility>>(RE::VTABLE_BSUtilityShader[0]);
	WindTreeBounds::Install();
	logger::info("[Wind] Installed tree geometry hooks");
}

void Wind::RecreateTreeWindSpringTextures(uint32_t a_qualityIndex)
{
	if (a_qualityIndex >= kTreeWindSpringFieldCount)
		return;

	auto* context = globals::d3d::context;
	UnbindTreeVertexFields(context);
	ID3D11ShaderResourceView* nullSrvs[4]{};
	context->CSSetShaderResources(0, ARRAYSIZE(nullSrvs), nullSrvs);
	ID3D11UnorderedAccessView* nullUavs[4]{};
	context->CSSetUnorderedAccessViews(0, ARRAYSIZE(nullUavs), nullUavs, nullptr);

	const uint32_t textureSize = kTreeWindSpringTextureSizes[a_qualityIndex];
	const auto ring = kRingResourceNames[a_qualityIndex];
	for (uint32_t textureIndex = 0; textureIndex < 2; ++textureIndex) {
		treeState.springResponseTextures[a_qualityIndex][textureIndex] =
			CreateRingTexture(textureSize, 1, DXGI_FORMAT_R16G16_FLOAT, std::format("Wind::TreeWindSpring{}Response{}", ring, textureIndex));
		treeState.springVelocityTextures[a_qualityIndex][textureIndex] =
			CreateRingTexture(textureSize, 1, DXGI_FORMAT_R16G16_FLOAT, std::format("Wind::TreeWindSpring{}Velocity{}", ring, textureIndex));
		treeState.transientTextures[a_qualityIndex][textureIndex] =
			CreateRingTexture(textureSize, kTreeWindTransientHeightCount, DXGI_FORMAT_R16G16B16A16_FLOAT, std::format("Wind::TreeWindTransient{}{}", ring, textureIndex));
		treeState.transientVelocityTextures[a_qualityIndex][textureIndex] =
			CreateRingTexture(textureSize, kTreeWindTransientHeightCount, DXGI_FORMAT_R16G16_FLOAT, std::format("Wind::TreeWindTransient{}Velocity{}", ring, textureIndex));
	}
	treeState.transientHistoryMask &= ~(1u << a_qualityIndex);
	treeState.springTextureIndices[a_qualityIndex] = 0;
	treeState.springInitialized[a_qualityIndex] = false;
	treeState.springFieldAvailable[a_qualityIndex] = false;
}

void Wind::SetupTreeWindResources()
{
	treeState.hasUpdated = false;
	treeState.springConstantBuffer = std::make_unique<ConstantBuffer>(ConstantBufferDesc<TreeWindSpringData>(), "Wind::TreeWindSpringData");
	for (uint32_t qualityIndex = 0; qualityIndex < kTreeWindSpringFieldCount; ++qualityIndex)
		RecreateTreeWindSpringTextures(qualityIndex);
	D3D11_SAMPLER_DESC samplerDesc{};
	samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
	DX::ThrowIfFailed(globals::d3d::device->CreateSamplerState(&samplerDesc, treeState.springSampler.put()));
	Util::SetResourceName(treeState.springSampler.get(), "Wind::TreeWindSpringSampler");
}

void Wind::AdvanceTreeWindSpring(ID3D11DeviceContext* a_context, uint32_t a_frame)
{
	const bool historyContinuous = treeState.hasUpdated && a_frame - treeState.lastUpdateFrame == 1u;
	const uint32_t previousTransientHistory = treeState.transientHistoryMask;
	if (!historyContinuous) {
		treeState.springInitialized.fill(false);
		treeState.transientHistoryMask = 0;
	}
	treeState.hasUpdated = true;
	treeState.lastUpdateFrame = a_frame;

	UnbindTreeVertexFields(a_context);

	RE::NiPoint3 center{};
	if (auto* player = RE::PlayerCharacter::GetSingleton())
		center = player->GetPosition();
	// All rings move in steps of one far-ring texel, so texels keep their world position between moves.
	const uint32_t anchorFieldIndex = kTreeWindSpringFieldCount - 1;
	const float anchorCellSize = kTreeWindSpringMaximumDistances[anchorFieldIndex] * 2.0f / static_cast<float>(kTreeWindSpringTextureSizes[anchorFieldIndex]);
	const float2 snappedCenter{ std::floor(center.x / anchorCellSize) * anchorCellSize, std::floor(center.y / anchorCellSize) * anchorCellSize };

	Settings sanitizedSettings = settings;
	SanitizeSettings(sanitizedSettings);
	TreeWindSpringData data{};
	const float frameTime = std::clamp(windFieldFrameTime, 0.0f, 0.25f);
	for (uint32_t qualityIndex = 0; qualityIndex < kTreeWindSpringFieldCount; ++qualityIndex) {
		const float fieldSize = kTreeWindSpringMaximumDistances[qualityIndex] * 2.0f;
		const float fieldHalfSize = fieldSize * 0.5f;
		const float2 nextFieldMinimum{ snappedCenter.x - fieldHalfSize, snappedCenter.y - fieldHalfSize };
		treeState.previousSpringFieldMinimum[qualityIndex] = treeState.springInitialized[qualityIndex] ? treeState.springFieldMinimum[qualityIndex] : nextFieldMinimum;
		treeState.springFieldMinimum[qualityIndex] = nextFieldMinimum;
		treeState.previousSpringFieldHeight[qualityIndex] = treeState.springInitialized[qualityIndex] ? treeState.springFieldHeight[qualityIndex] : center.z;
		treeState.springFieldHeight[qualityIndex] = center.z;
		data.fields[qualityIndex] = {
			treeState.springFieldMinimum[qualityIndex],
			treeState.previousSpringFieldMinimum[qualityIndex],
			center.z,
			frameTime,
			fieldSize,
			kTreeWindSpringTextureSizes[qualityIndex],
			treeState.springInitialized[qualityIndex] ? 0u : 1u,
			0u,
			kTreeWindSpringMaximumDistances[qualityIndex],
			treeState.previousSpringFieldHeight[qualityIndex]
		};
	}
	data.springFrequency = sanitizedSettings.treeWindSpringFrequency;
	data.springDamping = sanitizedSettings.treeWindSpringDamping;
	data.gustScale = sanitizedSettings.treeWindGustScale;
	data.gustSoftLimit = sanitizedSettings.treeWindGustSoftLimit;
	data.transientFieldMask = GetTransientFieldMask();
	data.transientSpringFrequency = sanitizedSettings.treeTransientSpringFrequency;
	data.transientSpringDamping = sanitizedSettings.treeTransientSpringDamping;
	const float2 ambient = GetBlendedAmbientWind();
	const float2 previousAmbient = historyContinuous ? treeState.previousAmbientWind : ambient;
	treeState.previousAmbientWind = ambient;
	data.ambientWind = float4{ ambient.x, ambient.y, previousAmbient.x, previousAmbient.y };
	data.treeResponse = float4{ sanitizedSettings.trunkWindBendSensitivity, sanitizedSettings.treeLeafBaseWindFlutterGain, 0.0f, 0.0f };

	uint32_t activeTransientCount = 0;
	{
		const std::lock_guard lock(transientWindImpulseMutex);
		activeTransientCount = activeTransientWindImpulseCount;
	}
	const uint32_t activeTransientFields = activeTransientCount ? data.transientFieldMask : 0u;

	UploadFieldData();
	ID3D11Buffer* constantBuffers[]{ treeState.springConstantBuffer->CB(), grassState.fieldConstantBuffer->CB() };
	a_context->CSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers);
	auto* fieldShader = treeState.springFieldComputeShader.Get(L"Data\\Shaders\\Wind\\TreeWindSpringCS.hlsl", {}, "cs_5_0", "UpdateField", "Wind::TreeWindSpringCS");
	ID3D11ComputeShader* ambientShader = nullptr;
	if ((activeTransientFields | treeState.transientHistoryMask) != kAllTreeWindFields)
		ambientShader = treeState.ambientFieldComputeShader.Get(L"Data\\Shaders\\Wind\\TreeWindSpringCS.hlsl", {}, "cs_5_0", "UpdateAmbientField", "Wind::TreeWindAmbientSpringCS");

	ID3D11ShaderResourceView* nullSrvs[4]{};
	ID3D11UnorderedAccessView* nullUavs[4]{};
	for (uint32_t qualityIndex = 0; qualityIndex < kTreeWindSpringFieldCount; ++qualityIndex) {
		const uint32_t fieldBit = 1u << qualityIndex;
		const bool updateTransients = !ambientShader || ((activeTransientFields | treeState.transientHistoryMask) & fieldBit);
		if (!updateTransients && !historyContinuous && (previousTransientHistory & fieldBit))
			ClearTransientTextures(a_context, treeState.transientTextures[qualityIndex], treeState.transientVelocityTextures[qualityIndex]);
		data.activeField = qualityIndex;
		data.fields[qualityIndex].fieldAvailable = 0u;
		treeState.springConstantBuffer->Update(data);

		auto* shader = updateTransients ? fieldShader : ambientShader;
		treeState.springFieldAvailable[qualityIndex] = false;
		if (!shader) {
			treeState.springInitialized[qualityIndex] = false;
			continue;
		}
		auto& response = treeState.springResponseTextures[qualityIndex];
		auto& velocity = treeState.springVelocityTextures[qualityIndex];
		auto& transient = treeState.transientTextures[qualityIndex];
		auto& transientVelocity = treeState.transientVelocityTextures[qualityIndex];
		const uint32_t current = treeState.springTextureIndices[qualityIndex];
		const uint32_t output = current ^ 1u;
		ID3D11ShaderResourceView* srvs[]{
			response[current]->srv.get(),
			velocity[current]->srv.get(),
			updateTransients ? transient[current]->srv.get() : nullptr,
			updateTransients ? transientVelocity[current]->srv.get() : nullptr
		};
		ID3D11UnorderedAccessView* uavs[]{
			response[output]->uav.get(),
			velocity[output]->uav.get(),
			updateTransients ? transient[output]->uav.get() : nullptr,
			updateTransients ? transientVelocity[output]->uav.get() : nullptr
		};
		a_context->CSSetShaderResources(0, ARRAYSIZE(srvs), srvs);
		a_context->CSSetUnorderedAccessViews(0, ARRAYSIZE(uavs), uavs, nullptr);
		a_context->CSSetShader(shader, nullptr, 0);
		DispatchRing(a_context, (kTreeWindSpringTextureSizes[qualityIndex] + 7) / 8, updateTransients ? kTreeWindTransientHeightCount : 1u, qualityIndex);
		treeState.springTextureIndices[qualityIndex] = output;
		if (!treeState.springInitialized[qualityIndex]) {
			// A fresh ring has no history: its first state stands in for the previous frame too.
			a_context->CSSetShaderResources(0, ARRAYSIZE(nullSrvs), nullSrvs);
			a_context->CSSetUnorderedAccessViews(0, ARRAYSIZE(nullUavs), nullUavs, nullptr);
			a_context->CopyResource(response[current]->resource.get(), response[output]->resource.get());
			a_context->CopyResource(velocity[current]->resource.get(), velocity[output]->resource.get());
			if (updateTransients) {
				a_context->CopyResource(transient[current]->resource.get(), transient[output]->resource.get());
				a_context->CopyResource(transientVelocity[current]->resource.get(), transientVelocity[output]->resource.get());
			}
		}
		treeState.springInitialized[qualityIndex] = true;
		treeState.springFieldAvailable[qualityIndex] = true;
		treeState.transientHistoryMask |= activeTransientFields & fieldBit;
	}

	a_context->CSSetShader(nullptr, nullptr, 0);
	ID3D11Buffer* nullBuffers[2]{};
	a_context->CSSetConstantBuffers(0, ARRAYSIZE(nullBuffers), nullBuffers);
	a_context->CSSetShaderResources(0, ARRAYSIZE(nullSrvs), nullSrvs);
	a_context->CSSetUnorderedAccessViews(0, ARRAYSIZE(nullUavs), nullUavs, nullptr);

	data.activeField = 0u;
	data.transientHistoryMask = treeState.transientHistoryMask;
	for (uint32_t qualityIndex = 0; qualityIndex < kTreeWindSpringFieldCount; ++qualityIndex) {
		data.fields[qualityIndex].initialize = 0u;
		data.fields[qualityIndex].fieldAvailable = treeState.springFieldAvailable[qualityIndex] ? 1u : 0u;
	}
	treeState.springConstantBuffer->Update(data);
}

void Wind::UpdateTreeWindSpring()
{
	if (!treeState.springConstantBuffer || !treeState.springSampler || !grassState.fieldConstantBuffer)
		return;
	for (uint32_t qualityIndex = 0; qualityIndex < kTreeWindSpringFieldCount; ++qualityIndex) {
		for (uint32_t textureIndex = 0; textureIndex < 2; ++textureIndex) {
			if (!treeState.springResponseTextures[qualityIndex][textureIndex] || !treeState.springVelocityTextures[qualityIndex][textureIndex] ||
				!treeState.transientTextures[qualityIndex][textureIndex] || !treeState.transientVelocityTextures[qualityIndex][textureIndex])
				return;
		}
	}

	auto* context = globals::d3d::context;
	const uint32_t frame = globals::state->frameCount;
	if (!treeState.hasUpdated || treeState.lastUpdateFrame != frame)
		AdvanceTreeWindSpring(context, frame);

	// Rebound on every bending draw: grass draws set VS b8 to their own instance data.
	ID3D11Buffer* springBuffer = treeState.springConstantBuffer->CB();
	std::array<ID3D11ShaderResourceView*, kTreeWindSpringFieldCount * 2> responseSrvs{};
	std::array<ID3D11ShaderResourceView*, kTreeWindSpringFieldCount * 2> transientSrvs{};
	for (uint32_t qualityIndex = 0; qualityIndex < kTreeWindSpringFieldCount; ++qualityIndex) {
		const uint32_t current = treeState.springTextureIndices[qualityIndex];
		responseSrvs[qualityIndex] = treeState.springResponseTextures[qualityIndex][current]->srv.get();
		responseSrvs[kTreeWindSpringFieldCount + qualityIndex] = treeState.springResponseTextures[qualityIndex][current ^ 1u]->srv.get();
		transientSrvs[qualityIndex] = treeState.transientTextures[qualityIndex][current]->srv.get();
		transientSrvs[kTreeWindSpringFieldCount + qualityIndex] = treeState.transientTextures[qualityIndex][current ^ 1u]->srv.get();
	}
	static_assert(kTreePreviousResponseSlot == kTreeResponseSlot + kTreeWindSpringFieldCount);
	static_assert(kTreePreviousTransientSlot == kTreeTransientSlot + kTreeWindSpringFieldCount);
	ID3D11SamplerState* sampler = treeState.springSampler.get();
	context->VSSetConstantBuffers(kTreeVertexConstantBufferSlot, 1, &springBuffer);
	context->VSSetShaderResources(kTreeResponseSlot, static_cast<UINT>(responseSrvs.size()), responseSrvs.data());
	context->VSSetShaderResources(kTreeTransientSlot, static_cast<UINT>(transientSrvs.size()), transientSrvs.data());
	context->VSSetSamplers(kTreeSamplerSlot, 1, &sampler);
}

void Wind::SetupTreeDraw(const RE::BSRenderPass* a_pass, RE::BSShader::Type a_type)
{
	auto* state = globals::state;
	if (!state || !state->permutationCB)
		return;
	auto& permutation = state->permutationData;

	WindTreeBounds::Bounds bounds;
	const bool bend = settings.enableTrunkBend && a_pass && a_pass->geometry && IsTreeGeometry(a_pass->geometry) &&
	                  SupportsTreeBend(a_type, state->currentVertexDescriptor) && WindTreeBounds::Read(*a_pass->geometry, bounds);
	if (bend) {
		permutation.TreeWindProbeBase = float4{ bounds.probeBase.x, bounds.probeBase.y, bounds.probeBase.z, 1.0f };
		permutation.TreeWindProbeTop = float4{ bounds.probeTop.x, bounds.probeTop.y, bounds.probeTop.z, bounds.height };
		permutation.TreeWindShape = float4{ kTreeUpperBendRange, kTreeMaximumDisplacementPercent, kTreeBendSensitivity, kTreeLeafSensitivity };
		permutation.TreeWindTransient = float4{ kTreeTransientMaximumBendMultiplier, kTreeLeafTransientFlutterMaximum, kTreeTransientWindInfluence, kTreeLeafTransientWindInfluence };
		UpdateTreeWindSpring();
		++treeState.bentDrawsThisFrame;
	} else if (permutation.TreeWindProbeBase.w != 0.0f) {
		// State uploads PerShader when it changes, so clearing here restores every following draw.
		permutation.TreeWindProbeBase = {};
		permutation.TreeWindProbeTop = {};
		permutation.TreeWindShape = {};
		permutation.TreeWindTransient = {};
	}

	// Every non-LOD Lighting/Utility vertex shader reads the bend switch from PerShader, which State binds to the pixel stage only.
	ID3D11Buffer* permutationBuffer = state->permutationCB->CB();
	globals::d3d::context->VSSetConstantBuffers(kPermutationSlot, 1, &permutationBuffer);
}
