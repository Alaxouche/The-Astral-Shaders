#include "ENBAdaptation.h"

#include "../EffectManager.h"
#include "../SettingManager.h"
#include "../TextureManager.h"
#include "Features/Effects11.h"
#include "Globals.h"
#include "State.h"
#include "Utils/D3D.h"

void ENBAdaptation::Execute()
{
	outputTextureName = nullptr;

	auto& textureManager = TextureManager::GetSingleton();

	auto* currentSRV = textureManager.GetDownsampleTextureBlurry();
	if (!currentSRV) {
		return;
	}

	SetShaderResourceVariable("TextureCurrent", currentSRV);

	if (!textureCurrent.texture)
		return;

	ExecuteTechnique("Downsample", textureCurrent);

	ID3D11ShaderResourceView* luminance = textureCurrent.srv.get();
	bool steadyDrawn = false;
	if (globals::features::effects11.settings.SteadyExposure) {
		if (auto* steady = DrawSteadyExposure(luminance)) {
			luminance = steady;
			steadyDrawn = true;
		}
	}
	UpdateEmitterCompensation(steadyDrawn);
	SetShaderResourceVariable("TextureCurrent", luminance);

	const auto [texturePreviousName, textureAdaptationName] = GetTextureNames();

	// Set input texture (previous frame's adaptation value)
	auto* texturePrevious = textureManager.GetCommonTexture(texturePreviousName);
	if (!texturePrevious) {
		return;
	}
	SetShaderResourceVariable("TexturePrevious", texturePrevious->srv.get());

	// Execute adaptation technique, writing to output texture
	auto* textureAdaptation = textureManager.GetCommonTexture(textureAdaptationName);
	if (!textureAdaptation) {
		return;
	}
	if (interiorActive && DrawInteriorAdaptation(luminance, texturePrevious->srv.get(), *textureAdaptation)) {
		// The engine gets the interior pass's result, as it would the preset's.
		outputTextureName = textureAdaptationName;
		return;
	}
	if (ExecuteTechnique("Draw", *textureAdaptation))
		outputTextureName = textureAdaptationName;
}

std::pair<const char*, const char*> ENBAdaptation::GetTextureNames()
{
	const bool swap = (TextureManager::GetSingleton().GetTextureSwap() & 1) != 0;
	return swap ? std::pair{ "TextureAdaptationSwap", "TextureAdaptation" } : std::pair{ "TextureAdaptation", "TextureAdaptationSwap" };
}

ID3D11ShaderResourceView* ENBAdaptation::GetOutputSRV() const
{
	if (!outputTextureName)
		return nullptr;
	auto* texture = TextureManager::GetSingleton().FindCommonTexture(outputTextureName);
	return texture ? texture->srv.get() : nullptr;
}

bool ENBAdaptation::DrawInteriorAdaptation(ID3D11ShaderResourceView* a_current, ID3D11ShaderResourceView* a_previous, TextureManager::Texture& a_target)
{
	if (!a_current || !a_previous || !a_target.rtv)
		return false;

	if (!interiorPS && !interiorPSFailed) {
		interiorPS = static_cast<ID3D11PixelShader*>(Util::CompileShader(L"Data\\Shaders\\Effects11\\AdaptationInteriorPS.hlsl", {}, "ps_5_0"));
		if (!interiorPS) {
			logger::error("[EFFECTS11] Failed to compile AdaptationInteriorPS.hlsl; interiors use the preset's adaptation");
			interiorPSFailed = true;
		}
	}
	if (!interiorPS)
		return false;

	auto context = globals::d3d::context;
	if (!interiorCB) {
		D3D11_BUFFER_DESC cbDesc{};
		cbDesc.ByteWidth = sizeof(InteriorCB);
		cbDesc.Usage = D3D11_USAGE_DYNAMIC;
		cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(globals::d3d::device->CreateBuffer(&cbDesc, nullptr, interiorCB.put())))
			return false;
		Util::SetResourceName(interiorCB.get(), "ENBAdaptation::InteriorCB");
	}

	D3D11_MAPPED_SUBRESOURCE mapped{};
	if (FAILED(context->Map(interiorCB.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		return false;
	*static_cast<InteriorCB*>(mapped.pData) = interiorValues;
	context->Unmap(interiorCB.get(), 0);

	ID3D11ShaderResourceView* srvs[] = { a_current, a_previous };
	DrawFullscreen(interiorPS, srvs, 2, interiorCB.get(), a_target, "Effects11::AdaptationInterior");
	return true;
}

ID3D11ShaderResourceView* ENBAdaptation::DrawSteadyExposure(ID3D11ShaderResourceView* a_current)
{
	if (!a_current || !textureSteady.rtv)
		return nullptr;

	if (!steadyPS && !steadyPSFailed) {
		steadyPS = static_cast<ID3D11PixelShader*>(Util::CompileShader(L"Data\\Shaders\\Effects11\\AdaptationSteadyPS.hlsl", {}, "ps_5_0"));
		if (!steadyPS) {
			logger::error("[EFFECTS11] Failed to compile AdaptationSteadyPS.hlsl; adaptation sees the full scene brightness");
			steadyPSFailed = true;
		}
	}
	if (!steadyPS)
		return nullptr;

	auto context = globals::d3d::context;
	if (!steadyCB) {
		D3D11_BUFFER_DESC cbDesc{};
		cbDesc.ByteWidth = sizeof(float4);
		cbDesc.Usage = D3D11_USAGE_DYNAMIC;
		cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(globals::d3d::device->CreateBuffer(&cbDesc, nullptr, steadyCB.put())))
			return nullptr;
		Util::SetResourceName(steadyCB.get(), "ENBAdaptation::SteadyCB");
	}

	D3D11_MAPPED_SUBRESOURCE mapped{};
	if (FAILED(context->Map(steadyCB.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		return nullptr;
	const float headroom = std::clamp(globals::features::effects11.settings.SteadyExposureHeadroom, Effects11::kMinSteadyHeadroom, Effects11::kMaxSteadyHeadroom);
	*static_cast<float4*>(mapped.pData) = { headroom, 0.0f, 0.0f, 0.0f };
	context->Unmap(steadyCB.get(), 0);

	DrawFullscreen(steadyPS, &a_current, 1, steadyCB.get(), textureSteady, "Effects11::AdaptationSteady");
	return textureSteady.srv.get();
}

void ENBAdaptation::DrawFullscreen(ID3D11PixelShader* a_shader, ID3D11ShaderResourceView* const* a_srvs, UINT a_srvCount, ID3D11Buffer* a_cb, TextureManager::Texture& a_target, const char* a_passName)
{
	auto context = globals::d3d::context;
	auto& effectManager = EffectManager::GetSingleton();

	D3D11_TEXTURE2D_DESC desc{};
	a_target.texture->GetDesc(&desc);
	D3D11_VIEWPORT viewport{};
	viewport.Width = static_cast<float>(desc.Width);
	viewport.Height = static_cast<float>(desc.Height);
	viewport.MaxDepth = 1.0f;
	context->RSSetViewports(1, &viewport);

	ID3D11RenderTargetView* rtv = a_target.rtv.get();
	context->OMSetRenderTargets(1, &rtv, nullptr);
	context->OMSetDepthStencilState(nullptr, 0);
	context->RSSetState(effectManager.rasterizerState.get());
	context->OMSetBlendState(effectManager.blendState.get(), nullptr, 0xFFFFFFFF);

	UINT stride = sizeof(float) * 5;
	UINT offset = 0;
	ID3D11Buffer* vertexBuffers[] = { effectManager.quadVertexBuffer.get() };
	context->IASetVertexBuffers(0, 1, vertexBuffers, &stride, &offset);
	context->IASetInputLayout(effectManager.inputLayout.get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

	context->VSSetShader(effectManager.copyVertexShader.get(), nullptr, 0);
	context->PSSetShader(a_shader, nullptr, 0);
	context->PSSetShaderResources(0, a_srvCount, a_srvs);
	context->PSSetConstantBuffers(0, 1, &a_cb);

	globals::profiler->BeginPass(a_passName);
	context->Draw(4, 0);
	globals::profiler->EndPass();

	ID3D11RenderTargetView* nullRTV = nullptr;
	context->OMSetRenderTargets(1, &nullRTV, nullptr);
	ID3D11ShaderResourceView* nullSRVs[2] = {};
	context->PSSetShaderResources(0, std::min<UINT>(a_srvCount, 2), nullSRVs);
}

void ENBAdaptation::UpdateEmitterCompensation(bool a_steady)
{
	const float timeFactor = std::clamp(interiorValues.Parameters.w, 0.0f, 1.0f);
	if (!a_steady || !textureCurrent.texture || !textureSteady.texture) {
		emitterCompensation += (1.0f - emitterCompensation) * timeFactor;
		std::fill(std::begin(readbackValid), std::end(readbackValid), false);
		return;
	}

	auto device = globals::d3d::device;
	auto context = globals::d3d::context;
	const uint32_t writeSlot = readbackFrame % kReadbackFrames;
	if (!readbackFull[writeSlot]) {
		D3D11_TEXTURE2D_DESC desc{};
		textureCurrent.texture->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		desc.MiscFlags = 0;
		for (uint32_t i = 0; i < kReadbackFrames; i++) {
			if (FAILED(device->CreateTexture2D(&desc, nullptr, readbackFull[i].put())) || FAILED(device->CreateTexture2D(&desc, nullptr, readbackSteady[i].put())))
				return;
			Util::SetResourceName(readbackFull[i].get(), "ENBAdaptation::ReadbackFull");
			Util::SetResourceName(readbackSteady[i].get(), "ENBAdaptation::ReadbackSteady");
		}
	}
	context->CopyResource(readbackFull[writeSlot].get(), textureCurrent.texture.get());
	context->CopyResource(readbackSteady[writeSlot].get(), textureSteady.texture.get());
	readbackValid[writeSlot] = true;
	readbackFrame++;

	// The oldest slot holds the copy from two frames ago; never stall on a copy the GPU has not finished
	const uint32_t readSlot = readbackFrame % kReadbackFrames;
	if (!readbackValid[readSlot])
		return;

	// The preset's adaptation target: the mean cell blended toward the brightest by its sensitivity, then clamped
	const float sensitivity = std::clamp(interiorValues.Parameters.z, 0.0f, 1.0f);
	const float minValue = interiorValues.Parameters.x;
	const float maxValue = std::max(interiorValues.Parameters.y, minValue);
	auto target = [&](ID3D11Texture2D* a_texture, float& o_value) {
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (FAILED(context->Map(a_texture, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)))
			return false;
		double sum = 0.0;
		float brightest = 0.0f;
		for (uint32_t y = 0; y < 16; y++) {
			const auto* row = reinterpret_cast<const float*>(static_cast<const uint8_t*>(mapped.pData) + y * mapped.RowPitch);
			for (uint32_t x = 0; x < 16; x++) {
				const float value = std::isfinite(row[x]) ? std::max(row[x], 0.0f) : 0.0f;
				sum += value;
				brightest = std::max(brightest, value);
			}
		}
		context->Unmap(a_texture, 0);
		const float mean = static_cast<float>(sum / 256.0);
		o_value = std::clamp(mean + (brightest - mean) * sensitivity, minValue, maxValue);
		return true;
	};
	float full = 0.0f;
	float steady = 0.0f;
	if (!target(readbackFull[readSlot].get(), full) || !target(readbackSteady[readSlot].get(), steady))
		return;
	const float ratio = full > 1e-6f ? std::clamp(steady / full, 0.05f, 1.0f) : 1.0f;
	emitterCompensation += (ratio - emitterCompensation) * timeFactor;
}

void ENBAdaptation::ClearShaderCache()
{
	if (interiorPS) {
		interiorPS->Release();
		interiorPS = nullptr;
	}
	interiorPSFailed = false;
	if (steadyPS) {
		steadyPS->Release();
		steadyPS = nullptr;
	}
	steadyPSFailed = false;
}

void ENBAdaptation::UpdateEffectVariables()
{
	auto& settingManager = SettingManager::GetSingleton();

	if (!idsCached) {
		exterior = { settingManager.GetSettingID("ForceMinMaxValues", "ADAPTATION"), settingManager.GetSettingID("AdaptationTime", "ADAPTATION"),
			settingManager.GetSettingID("AdaptationMin", "ADAPTATION"), settingManager.GetSettingID("AdaptationMax", "ADAPTATION"),
			settingManager.GetSettingID("AdaptationSensitivity", "ADAPTATION") };
		interior = { settingManager.GetSettingID("ForceMinMaxValuesInterior", "ADAPTATION"), settingManager.GetSettingID("AdaptationTimeInterior", "ADAPTATION"),
			settingManager.GetSettingID("AdaptationMinInterior", "ADAPTATION"), settingManager.GetSettingID("AdaptationMaxInterior", "ADAPTATION"),
			settingManager.GetSettingID("AdaptationSensitivityInterior", "ADAPTATION") };
		idUseInterior = settingManager.GetSettingID("UseInteriorValues", "ADAPTATION");
		idsCached = true;
	}

	interiorActive = settingManager.GetValue<bool>(idUseInterior) && EffectManager::GetSingleton().commonData.eInteriorFactor > 0.5f;
	const auto& ids = interiorActive ? interior : exterior;

	auto forceMinMaxValues = settingManager.GetValue<bool>(ids.forceMinMax);

	float adaptationTime = settingManager.GetValue<float>(ids.time);
	float deltaTime = (globals::game::deltaTime) ? (*globals::game::deltaTime) : 0.0f;

	float4 adaptationParameters{};
	adaptationParameters.x = !forceMinMaxValues ? 0.0f : settingManager.GetValue<float>(ids.min);
	adaptationParameters.y = !forceMinMaxValues ? 65535.0f : settingManager.GetValue<float>(ids.max);
	adaptationParameters.z = settingManager.GetValue<float>(ids.sensitivity);
	adaptationParameters.w = std::clamp((adaptationTime > 0.0f) ? (deltaTime / adaptationTime) : 1.0f, 0.0f, 1.0f);

	// The interior pass clamps only when asked, unlike AdaptationParameters whose 0..65535 stands for "no clamp"
	interiorValues.Parameters = adaptationParameters;
	interiorValues.Options = { forceMinMaxValues ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f };

	SetVectorVariable("AdaptationParameters", &adaptationParameters, sizeof(adaptationParameters));
}

void ENBAdaptation::CreateEffectTextures()
{
	textureCurrent = CreateTexture(16, 16, DXGI_FORMAT_R32_FLOAT, "ENBAdaptation::TextureCurrent");
	textureSteady = CreateTexture(16, 16, DXGI_FORMAT_R32_FLOAT, "ENBAdaptation::TextureSteady");
}
