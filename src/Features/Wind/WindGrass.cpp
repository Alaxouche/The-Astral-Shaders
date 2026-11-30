#include "Features/Wind.h"

#include "Globals.h"
#include "GpuPass.h"
#include "State.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string_view>

using namespace WindSettingsLimits;

namespace
{
	// RunGrass VS bindings, mirrored in Wind/GrassWindSpring.hlsli.
	constexpr UINT kGrassVertexConstantBufferSlot = 3;
	constexpr UINT kGrassVertexResponseSlot = 105;
	constexpr UINT kGrassVertexPreviousResponseSlot = 108;
	constexpr UINT kGrassVertexSamplerSlot = 14;
	// GrassWindSpringCS bindings.
	constexpr UINT kComputeSpringSlot = 0;
	constexpr UINT kComputeFieldSlot = 1;

	constexpr std::array<std::string_view, kGrassWindSpringQualityRangeCount> kRingResourceNames{ "Near", "Mid", "Far" };

	void UnbindGrassVertexFields(ID3D11DeviceContext* a_context)
	{
		std::array<ID3D11ShaderResourceView*, kGrassWindSpringQualityRangeCount * 2> nullSrvs{};
		a_context->VSSetShaderResources(kGrassVertexResponseSlot, static_cast<UINT>(nullSrvs.size()), nullSrvs.data());
	}
}

void Wind::RecreateGrassWindSpringTextures(uint32_t a_qualityIndex, uint32_t a_textureSize)
{
	if (a_qualityIndex >= kGrassWindSpringQualityRangeCount)
		return;

	auto* context = globals::d3d::context;
	UnbindGrassVertexFields(context);
	ID3D11ShaderResourceView* nullSrvs[2]{};
	context->CSSetShaderResources(0, ARRAYSIZE(nullSrvs), nullSrvs);
	ID3D11UnorderedAccessView* nullUavs[2]{};
	context->CSSetUnorderedAccessViews(0, ARRAYSIZE(nullUavs), nullUavs, nullptr);

	for (uint32_t textureIndex = 0; textureIndex < 2; ++textureIndex) {
		grassState.springResponseTextures[a_qualityIndex][textureIndex].reset();
		grassState.springVelocityTextures[a_qualityIndex][textureIndex].reset();
	}

	D3D11_TEXTURE2D_DESC textureDesc{
		.Width = a_textureSize,
		.Height = a_textureSize,
		.MipLevels = 1,
		.ArraySize = 1,
		.Format = DXGI_FORMAT_R16G16B16A16_FLOAT,
		.SampleDesc = { .Count = 1 },
		.Usage = D3D11_USAGE_DEFAULT,
		.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS
	};
	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{
		.Format = textureDesc.Format,
		.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
		.Texture2D = { .MostDetailedMip = 0, .MipLevels = 1 }
	};
	D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{
		.Format = textureDesc.Format,
		.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D,
		.Texture2D = { .MipSlice = 0 }
	};
	const float clearValue[4]{};
	for (uint32_t textureIndex = 0; textureIndex < 2; ++textureIndex) {
		const std::string responseName = std::format("Wind::GrassWindSpring{}Response{}", kRingResourceNames[a_qualityIndex], textureIndex);
		auto& response = grassState.springResponseTextures[a_qualityIndex][textureIndex];
		response = std::make_unique<Texture2D>(textureDesc, responseName.c_str());
		response->CreateSRV(srvDesc);
		response->CreateUAV(uavDesc);
		context->ClearUnorderedAccessViewFloat(response->uav.get(), clearValue);

		const std::string velocityName = std::format("Wind::GrassWindSpring{}Velocity{}", kRingResourceNames[a_qualityIndex], textureIndex);
		auto& velocity = grassState.springVelocityTextures[a_qualityIndex][textureIndex];
		velocity = std::make_unique<Texture2D>(textureDesc, velocityName.c_str());
		velocity->CreateSRV(srvDesc);
		velocity->CreateUAV(uavDesc);
		context->ClearUnorderedAccessViewFloat(velocity->uav.get(), clearValue);
	}
	grassState.springTextureSizes[a_qualityIndex] = a_textureSize;
	grassState.springTextureIndices[a_qualityIndex] = 0;
	grassState.springInitialized[a_qualityIndex] = false;
	grassState.springFieldAvailable[a_qualityIndex] = false;
}

void Wind::SetupResources()
{
	grassState.springConstantBuffer = std::make_unique<ConstantBuffer>(
		ConstantBufferDesc<GrassWindSpringData>(), "Wind::GrassWindSpringData");
	grassState.fieldConstantBuffer = std::make_unique<ConstantBuffer>(
		ConstantBufferDesc<WindFieldGPUData>(), "Wind::WindFieldData");
	Settings sanitizedSettings = settings;
	SanitizeSettings(sanitizedSettings);
	for (uint32_t qualityIndex = 0; qualityIndex < kGrassWindSpringQualityRangeCount; ++qualityIndex)
		RecreateGrassWindSpringTextures(qualityIndex, sanitizedSettings.grassWindSpringQuality[qualityIndex].textureSize);

	D3D11_SAMPLER_DESC samplerDesc{};
	samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
	DX::ThrowIfFailed(globals::d3d::device->CreateSamplerState(&samplerDesc, grassState.springSampler.put()));
	Util::SetResourceName(grassState.springSampler.get(), "Wind::GrassWindSpringSampler");

	SetupTreeWindResources();
}

void Wind::ClearShaderCache()
{
	grassState.springComputeShader.Reset();
	treeState.springFieldComputeShader.Reset();
	treeState.ambientFieldComputeShader.Reset();
}

void Wind::AdvanceGrassWindSpring(ID3D11DeviceContext* a_context)
{
	Settings sanitizedSettings = settings;
	SanitizeSettings(sanitizedSettings);
	RE::NiPoint3 center{};
	if (auto* player = RE::PlayerCharacter::GetSingleton())
		center = player->GetPosition();
	// The rings follow the player in steps of one near-ring texel, so texels keep their world position between moves.
	const float anchorCellSize = sanitizedSettings.grassWindSpringQuality[0].maxDistance * 2.0f /
	                             static_cast<float>(sanitizedSettings.grassWindSpringQuality[0].textureSize);
	const float2 snappedCenter{
		std::floor(center.x / anchorCellSize) * anchorCellSize,
		std::floor(center.y / anchorCellSize) * anchorCellSize
	};

	GrassWindSpringData data{};
	data.transientFieldMask = GetTransientFieldMask();
	data.flutterFrequency = sanitizedSettings.grassWindFlutterFrequency;
	data.transientFlutterStrength = sanitizedSettings.grassTransientFlutterStrength;
	data.transientFlutterFrequency = sanitizedSettings.grassTransientFlutterFrequency;
	data.transientResponseRadians = DirectX::XMConvertToRadians(sanitizedSettings.grassTransientBendStrength);
	data.transientFlutterHalfLife = sanitizedSettings.grassTransientFlutterHalfLife;
	data.flutterGustInfluence = sanitizedSettings.grassWindFlutterGustInfluence;
	data.flutterWaveScale = sanitizedSettings.grassWindFlutterWaveScale;
	data.flutterAmplitudeResponse = float3(
		sanitizedSettings.grassWindFlutterAmplitudeResponse[0],
		sanitizedSettings.grassWindFlutterAmplitudeResponse[1],
		sanitizedSettings.grassWindFlutterAmplitudeResponse[2]);
	data.enableAmbientGrassWind = sanitizedSettings.enableAmbientGrassWind ? 1u : 0u;
	data.enableSpringBend = sanitizedSettings.enableGrassWindSpringBend ? 1u : 0u;
	data.compressionToBend = sanitizedSettings.grassWindCompressionToBend;
	data.flutterStrength = sanitizedSettings.grassWindFlutterStrength;
	data.overrideWindIntensity = sanitizedSettings.overrideTrunkWindIntensity ? 1u : 0u;
	data.windIntensityOverride = sanitizedSettings.trunkWindIntensityOverride;

	const float fieldHeight = center.z;
	const float frameTime = std::clamp(windFieldFrameTime, 0.0f, 0.25f);
	const float responseRadians = DirectX::XMConvertToRadians(sanitizedSettings.grassWindResponse);
	const float maximumTiltRadians = DirectX::XMConvertToRadians(sanitizedSettings.grassWindMaximumTilt);
	const float springFrequency = sanitizedSettings.enableGrassWindSpring ? sanitizedSettings.grassWindSpringFrequency : 0.0f;
	for (uint32_t qualityIndex = 0; qualityIndex < kGrassWindSpringQualityRangeCount; ++qualityIndex) {
		const auto& quality = sanitizedSettings.grassWindSpringQuality[qualityIndex];
		const float fieldSize = quality.maxDistance * 2.0f;
		if (quality.textureSize != grassState.springTextureSizes[qualityIndex])
			RecreateGrassWindSpringTextures(qualityIndex, quality.textureSize);
		if (fieldSize != grassState.springWorldSizes[qualityIndex]) {
			grassState.springWorldSizes[qualityIndex] = fieldSize;
			grassState.springInitialized[qualityIndex] = false;
			grassState.springFieldAvailable[qualityIndex] = false;
		}
		const float fieldHalfSize = fieldSize * 0.5f;
		const float2 nextFieldMinimum{ snappedCenter.x - fieldHalfSize, snappedCenter.y - fieldHalfSize };
		grassState.previousSpringFieldMinimum[qualityIndex] = grassState.springInitialized[qualityIndex] ?
		                                                          grassState.springFieldMinimum[qualityIndex] :
		                                                          nextFieldMinimum;
		grassState.springFieldMinimum[qualityIndex] = nextFieldMinimum;
		data.fields[qualityIndex] = {
			grassState.springFieldMinimum[qualityIndex],
			grassState.previousSpringFieldMinimum[qualityIndex],
			fieldHeight,
			frameTime,
			responseRadians,
			maximumTiltRadians,
			sanitizedSettings.grassWindSensitivity,
			springFrequency,
			sanitizedSettings.grassWindSpringDamping,
			grassState.springInitialized[qualityIndex] ? 0u : 1u,
			0u,
			fieldSize,
			quality.textureSize,
			quality.maxDistance
		};
	}

	auto* shader = sanitizedSettings.enableAmbientGrassWind ?
	                   grassState.springComputeShader.Get(L"Data\\Shaders\\Wind\\GrassWindSpringCS.hlsl", {}, "cs_5_0", "main", "Wind::GrassWindSpringCS") :
	                   nullptr;
	if (shader) {
		UploadFieldData();
		// This frame's outputs were last frame's "previous" fields, still bound to the grass vertex shader.
		UnbindGrassVertexFields(a_context);
		ID3D11Buffer* constantBuffers[]{ grassState.springConstantBuffer->CB(), grassState.fieldConstantBuffer->CB() };
		a_context->CSSetConstantBuffers(kComputeSpringSlot, ARRAYSIZE(constantBuffers), constantBuffers);
		a_context->CSSetShader(shader, nullptr, 0);
	}

	ID3D11ShaderResourceView* nullSrvs[2]{};
	ID3D11UnorderedAccessView* nullUavs[2]{};
	for (uint32_t qualityIndex = 0; qualityIndex < kGrassWindSpringQualityRangeCount; ++qualityIndex) {
		grassState.springFieldAvailable[qualityIndex] = false;
		if (!shader) {
			grassState.springInitialized[qualityIndex] = false;
			continue;
		}
		data.activeField = qualityIndex;
		data.fields[qualityIndex].fieldAvailable = 0u;
		grassState.springConstantBuffer->Update(data);
		const uint32_t currentTextureIndex = grassState.springTextureIndices[qualityIndex];
		const uint32_t outputTextureIndex = currentTextureIndex ^ 1u;
		ID3D11ShaderResourceView* srvs[]{
			grassState.springResponseTextures[qualityIndex][currentTextureIndex]->srv.get(),
			grassState.springVelocityTextures[qualityIndex][currentTextureIndex]->srv.get()
		};
		a_context->CSSetShaderResources(0, ARRAYSIZE(srvs), srvs);
		ID3D11UnorderedAccessView* uavs[]{
			grassState.springResponseTextures[qualityIndex][outputTextureIndex]->uav.get(),
			grassState.springVelocityTextures[qualityIndex][outputTextureIndex]->uav.get()
		};
		a_context->CSSetUnorderedAccessViews(0, ARRAYSIZE(uavs), uavs, nullptr);
		{
			CS_GPU_PASS("Wind::GrassWindSpringUpdate");
			const uint32_t groups = (data.fields[qualityIndex].textureSize + 7) / 8;
			a_context->Dispatch(groups, groups, 1);
		}
		grassState.springTextureIndices[qualityIndex] = outputTextureIndex;
		grassState.springFieldAvailable[qualityIndex] = true;
		if (!grassState.springInitialized[qualityIndex]) {
			// A fresh ring has no history: copy its first state into the "previous" pair so motion vectors start at rest.
			a_context->CSSetShaderResources(0, ARRAYSIZE(srvs), nullSrvs);
			a_context->CSSetUnorderedAccessViews(0, ARRAYSIZE(uavs), nullUavs, nullptr);
			a_context->CopyResource(grassState.springResponseTextures[qualityIndex][currentTextureIndex]->resource.get(),
				grassState.springResponseTextures[qualityIndex][outputTextureIndex]->resource.get());
			a_context->CopyResource(grassState.springVelocityTextures[qualityIndex][currentTextureIndex]->resource.get(),
				grassState.springVelocityTextures[qualityIndex][outputTextureIndex]->resource.get());
		}
		grassState.springInitialized[qualityIndex] = true;
	}

	if (shader) {
		a_context->CSSetShader(nullptr, nullptr, 0);
		ID3D11Buffer* nullBuffers[2]{};
		a_context->CSSetConstantBuffers(kComputeSpringSlot, ARRAYSIZE(nullBuffers), nullBuffers);
		a_context->CSSetShaderResources(0, ARRAYSIZE(nullSrvs), nullSrvs);
		a_context->CSSetUnorderedAccessViews(0, ARRAYSIZE(nullUavs), nullUavs, nullptr);
	}

	data.activeField = 0u;
	for (uint32_t qualityIndex = 0; qualityIndex < kGrassWindSpringQualityRangeCount; ++qualityIndex) {
		data.fields[qualityIndex].initialize = 0u;
		data.fields[qualityIndex].fieldAvailable = grassState.springFieldAvailable[qualityIndex] ? 1u : 0u;
	}
	grassState.springConstantBuffer->Update(data);
}

void Wind::UpdateGrassWindSpring()
{
	if (!loaded || !grassState.springConstantBuffer || !grassState.fieldConstantBuffer || !grassState.springSampler)
		return;
	for (uint32_t qualityIndex = 0; qualityIndex < kGrassWindSpringQualityRangeCount; ++qualityIndex) {
		if (!grassState.springResponseTextures[qualityIndex][0] || !grassState.springResponseTextures[qualityIndex][1] ||
			!grassState.springVelocityTextures[qualityIndex][0] || !grassState.springVelocityTextures[qualityIndex][1])
			return;
	}

	auto* context = globals::d3d::context;
	const uint32_t frame = globals::state->frameCount;
	if (grassState.lastUpdateFrame != frame) {
		grassState.lastUpdateFrame = frame;
		AdvanceGrassWindSpring(context);
	}

	// Rebound on every grass setup: Tree Wind's b3 and the Windswept Tree LOD DLL's t110 are set between grass draws.
	ID3D11Buffer* springBuffer = grassState.springConstantBuffer->CB();
	std::array<ID3D11ShaderResourceView*, kGrassWindSpringQualityRangeCount * 2> springSrvs{};
	for (uint32_t qualityIndex = 0; qualityIndex < kGrassWindSpringQualityRangeCount; ++qualityIndex) {
		const uint32_t currentTextureIndex = grassState.springTextureIndices[qualityIndex];
		springSrvs[qualityIndex] = grassState.springResponseTextures[qualityIndex][currentTextureIndex]->srv.get();
		springSrvs[kGrassWindSpringQualityRangeCount + qualityIndex] = grassState.springResponseTextures[qualityIndex][currentTextureIndex ^ 1u]->srv.get();
	}
	static_assert(kGrassVertexPreviousResponseSlot == kGrassVertexResponseSlot + kGrassWindSpringQualityRangeCount);
	ID3D11SamplerState* sampler = grassState.springSampler.get();
	context->VSSetConstantBuffers(kGrassVertexConstantBufferSlot, 1, &springBuffer);
	context->VSSetShaderResources(kGrassVertexResponseSlot, static_cast<UINT>(springSrvs.size()), springSrvs.data());
	context->VSSetSamplers(kGrassVertexSamplerSlot, 1, &sampler);
}
