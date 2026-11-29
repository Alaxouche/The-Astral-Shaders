#include "MotionBlur.h"

#include "CSEditor/SceneManager/SceneWidgetInterceptor.h"
#include "Features/PostProcessing.h"
#include "Features/Upscaling.h"
#include "ShaderCache.h"
#include "State.h"
#include "Util.h"

#include <cstdio>

#pragma warning(disable: 4324)

// Define serialization for settings
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	MotionBlur::Settings,
	VelocityScale,
	SampleCount,
	ScalePreset,
	Strength,
	MaxBlurRadius,
	Source,
	Axes,
	Cameras,
	FirstPerson)

namespace
{
	/** @brief Returns `value` when it names one of an enum's `count` entries, otherwise `fallback`. */
	template <class E>
	E ValidEnum(E value, int count, E fallback)
	{
		const int index = static_cast<int>(value);
		return index >= 0 && index < count ? value : fallback;
	}
}

void MotionBlur::SetupResources()
{
	auto device = globals::d3d::device;

	// Create sampler
	D3D11_SAMPLER_DESC samplerDesc = {
		.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR,
		.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
		.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
		.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
		.ComparisonFunc = D3D11_COMPARISON_NEVER,
		.MinLOD = 0,
		.MaxLOD = D3D11_FLOAT32_MAX
	};

	linearSampler = nullptr;
	DX::ThrowIfFailed(device->CreateSamplerState(&samplerDesc, linearSampler.put()));
	Util::SetResourceName(linearSampler.get(), "MotionBlur::LinearSampler");

	// Compile shaders
	CompileComputeShaders();

	try {
		constantBuffer = eastl::make_unique<ConstantBuffer>(ConstantBufferDesc<MotionBlurConstantBuffer>(), "MotionBlur::Constants");
	} catch (const std::exception& e) {
		logger::error("Motion blur error initializing constant buffer: {}", e.what());
	}

	logger::info("Motion blur resources initialized");
}

void MotionBlur::CompileComputeShaders()
{
	const std::vector<ComputeShaderCompileInfo> shaderInfos = {
		{ &velocityPassShader, "motionblur_velocitypass.cs.hlsl" },
		{ &horizontalPassShader, "motionblur_horizontalpass.cs.hlsl" },
		{ &verticalPassShader, "motionblur_verticalpass.cs.hlsl" },
		{ &neighborMaxPassShader, "motionblur_neighborpass.cs.hlsl" },
		{ &blurPassShader, "motionblur_blurpass.cs.hlsl" },
	};

	CompileComputeShadersAsync(L"Data\\Shaders\\PostProcessing\\MotionBlur", shaderInfos);
}

void MotionBlur::ClearShaderCache()
{
	BumpShaderGeneration();
	{
		std::lock_guard lock(shaderMutex);
		// Release resources
		velocityPassShader = nullptr;
		horizontalPassShader = nullptr;
		verticalPassShader = nullptr;
		neighborMaxPassShader = nullptr;
		blurPassShader = nullptr;
	}

	velocityTexture = nullptr;
	horizontalPassTexture = nullptr;
	verticalPassTexture = nullptr;
	neighborMaxTexture = nullptr;
	blurOutputTexture = nullptr;

	lastWidth = lastHeight = 0;
	lastFormat = DXGI_FORMAT_UNKNOWN;
	tileSize = 0;

	globals::shaderCache->InvalidateShaderSources();
	CompileComputeShaders();
}

void MotionBlur::RestoreDefaultSettings()
{
	// Reset to defaults
	settings = Settings{};
}

void MotionBlur::LoadSettings(json& j)
{
	try {
		settings = j;

		// Enforce valid ranges
		settings.VelocityScale = std::clamp(settings.VelocityScale, 10.0f, 800.0f);
		settings.SampleCount = std::clamp(settings.SampleCount, 4, 24);
		settings.Strength = std::clamp(settings.Strength, 0.0f, 2.0f);
		settings.MaxBlurRadius = std::clamp(settings.MaxBlurRadius, MinBlurRadius, MaxBlurRadiusLimit);

		// Ensure valid enum values
		settings.ScalePreset = ValidEnum(settings.ScalePreset, 5, MotionScale::Medium);
		settings.Source = ValidEnum(settings.Source, 3, MotionSource::CameraAndObjects);
		settings.Axes = ValidEnum(settings.Axes, 3, BlurAxes::Both);
		settings.Cameras = ValidEnum(settings.Cameras, 3, CameraFilter::Both);
		settings.FirstPerson = ValidEnum(settings.FirstPerson, 2, FirstPersonModel::OwnMotion);
	} catch (json::exception&) {
		RestoreDefaultSettings();
	}
}

void MotionBlur::SaveSettings(json& j)
{
	j = settings;
}

void MotionBlur::DrawSettings()
{
	// Motion scale presets
	const char* presets[] = {
		T("feature.post_processing.motion_blur.preset_very_short", "Very Short"),
		T("feature.post_processing.motion_blur.preset_short", "Short"),
		T("feature.post_processing.motion_blur.preset_medium", "Medium"),
		T("feature.post_processing.motion_blur.preset_long", "Long"),
		T("feature.post_processing.motion_blur.preset_very_long", "Very Long")
	};

	const auto* cam = owner ? owner->GetActivePhysicalCameraState() : nullptr;
	if (cam)
		DrawCameraControlledNote(T("feature.post_processing.motion_blur.controlled_by_shutter", "Motion length follows Cinematic Camera's shutter angle."));
	ImGui::BeginDisabled(cam != nullptr);

	{
		int preset = static_cast<int>(settings.ScalePreset);
		const SceneWidgetInterceptor::ProxyScope proxy(&settings.ScalePreset, 1.0f);
		if (ImGui::Combo(T("feature.post_processing.motion_blur.motion_length", "Motion Length"), &preset, presets, IM_ARRAYSIZE(presets)) && !SceneWidgetInterceptor::IsArmed())
			settings.ScalePreset = static_cast<MotionScale>(preset);
	}

	ImGui::EndDisabled();
	if (cam) {
		char scale[128];
		std::snprintf(scale, sizeof(scale), T("feature.post_processing.motion_blur.effective_shutter_scale", "Effective Velocity Scale (shutter %.0f°): %.0f"),
			cam->ShutterAngleDeg,
			std::clamp(CinematicCamera::kMotionBlurReferenceScale * cam->ShutterAngleDeg / 180.0f, 10.0f, 800.0f));
		Util::SettingHint(scale, false);
	}

	ImGui::SliderFloat(T("feature.post_processing.motion_blur.strength", "Strength"), &settings.Strength, 0.0f, 2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	Util::HoverTip(T("feature.post_processing.motion_blur.strength_tooltip", "Multiplies the blur length set by Motion Length.\n0 turns the blur off, 2 doubles it."));

	ImGui::SliderFloat(T("feature.post_processing.motion_blur.max_blur_length", "Max Blur Length"), &settings.MaxBlurRadius, MinBlurRadius, MaxBlurRadiusLimit, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
	Util::HoverTip(T("feature.post_processing.motion_blur.max_blur_length_tooltip", "Longest blur, in pixels on a 1920-wide screen (other resolutions scale it).\nLonger allows stronger blur on fast motion but spreads the samples further apart."));

	// Samples (each UI sample represents 2 actual samples)
	ImGui::SliderInt(T("feature.post_processing.motion_blur.samples", "Samples"), &settings.SampleCount, 4, 24, "%d", ImGuiSliderFlags_AlwaysClamp);
	Util::HoverTip(T("feature.post_processing.motion_blur.sample_count_is_doubled_internally_for_smoother_results", "Sample count is doubled internally for smoother results.\nMore samples = better quality but slower performance"));

	const char* sources[] = {
		T("feature.post_processing.motion_blur.source_camera_and_objects", "Camera + Objects"),
		T("feature.post_processing.motion_blur.source_objects_only", "Objects Only"),
		T("feature.post_processing.motion_blur.source_camera_only", "Camera Only")
	};
	ImGui::Combo(T("feature.post_processing.motion_blur.source", "Motion Source"), reinterpret_cast<int*>(&settings.Source), sources, IM_ARRAYSIZE(sources));
	Util::HoverTip(T("feature.post_processing.motion_blur.source_tooltip", "Camera + Objects: blur from everything that moves on screen.\nObjects Only: blur moving characters, creatures and props, but not the world when the camera turns or travels.\nCamera Only: blur the whole scene from camera movement and ignore what moves by itself."));

	const char* axes[] = {
		T("feature.post_processing.motion_blur.axes_both", "Both"),
		T("feature.post_processing.motion_blur.axes_horizontal", "Horizontal Only"),
		T("feature.post_processing.motion_blur.axes_vertical", "Vertical Only")
	};
	ImGui::Combo(T("feature.post_processing.motion_blur.axes", "Blur Direction"), reinterpret_cast<int*>(&settings.Axes), axes, IM_ARRAYSIZE(axes));
	Util::HoverTip(T("feature.post_processing.motion_blur.axes_tooltip", "Screen axes the blur may follow. Horizontal Only keeps looking up and down sharp; Vertical Only keeps turning sideways sharp."));

	const char* cameras[] = {
		T("feature.post_processing.motion_blur.cameras_both", "First and Third Person"),
		T("feature.post_processing.motion_blur.cameras_first_person", "First Person Only"),
		T("feature.post_processing.motion_blur.cameras_third_person", "Third Person Only")
	};
	ImGui::Combo(T("feature.post_processing.motion_blur.cameras", "Active In"), reinterpret_cast<int*>(&settings.Cameras), cameras, IM_ARRAYSIZE(cameras));
	Util::HoverTip(T("feature.post_processing.motion_blur.cameras_tooltip", "Camera views that get motion blur. Third person also covers the other non-first-person cameras (free camera, mounts, furniture, kill moves)."));

	const char* firstPerson[] = {
		T("feature.post_processing.motion_blur.first_person_own_motion", "Own Motion"),
		T("feature.post_processing.motion_blur.first_person_sharp", "Keep Sharp")
	};
	ImGui::Combo(T("feature.post_processing.motion_blur.first_person", "First-Person Arms"), reinterpret_cast<int*>(&settings.FirstPerson), firstPerson, IM_ARRAYSIZE(firstPerson));
	Util::HoverTip(T("feature.post_processing.motion_blur.first_person_tooltip", "Own Motion: the first-person arms and weapon blur only from their animation (weapon swings), never from turning the camera they are attached to.\nKeep Sharp: never blur them."));
}

bool MotionBlur::IsCameraViewAllowed() const
{
	if (settings.Cameras == CameraFilter::Both)
		return true;
	const auto* camera = RE::PlayerCamera::GetSingleton();
	const bool firstPerson = camera && camera->IsInFirstPerson();
	return settings.Cameras == CameraFilter::FirstPerson ? firstPerson : !firstPerson;
}

uint32_t MotionBlur::ComputeTileSize(uint32_t width) const
{
	const float radius = std::clamp(settings.MaxBlurRadius, MinBlurRadius, MaxBlurRadiusLimit) * static_cast<float>(width) / ReferenceWidth;
	return std::max(8u, static_cast<uint32_t>(std::ceil(radius)));
}

void MotionBlur::Draw(TextureInfo& inout_tex)
{
	// Skip if disabled
	if (!enabled || settings.Strength <= 0.0f || !IsCameraViewAllowed())
		return;

	if (!AllShadersReady({ &velocityPassShader, &horizontalPassShader, &verticalPassShader, &neighborMaxPassShader, &blurPassShader }))
		return;

	try {
		auto renderer = globals::game::renderer;
		if (!renderer) {
			logger::error("Motion blur error: Renderer is null");
			return;
		}

		// First validate that motion vector and post-upscale depth resources exist and are valid
		auto& motionVectorTex = renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMOTION_VECTOR];
		auto* depthSRV = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN].depthSRV;

		// Check that the required resources are valid
		if (!motionVectorTex.texture || !motionVectorTex.SRV) {
			logger::error("Motion blur error: Motion vector texture is invalid");
			return;
		}

		if (!depthSRV) {
			logger::error("Motion blur error: Depth texture is invalid");
			return;
		}

		// Check that the input texture is valid
		if (!inout_tex.tex || !inout_tex.srv) {
			logger::error("Motion blur error: Input texture is invalid");
			return;
		}

		// Check for resize and update resources if needed
		CheckAndResizeResources(inout_tex);
		if (!velocityTexture || !blurOutputTexture || tileSize == 0)
			return;

		// Compute dynamic resolution dimensions for dispatch (without overwriting lastWidth/lastHeight
		// which are used for resource size tracking)
		dynamicWidth = lastWidth;
		dynamicHeight = lastHeight;
		if (dynamicWidth > 0 && dynamicHeight > 0) {
			float2 res = { (float)dynamicWidth, (float)dynamicHeight };
			res = Util::ConvertToDynamic(res);
			dynamicWidth = std::clamp((uint32_t)res.x, 1u, lastWidth);
			dynamicHeight = std::clamp((uint32_t)res.y, 1u, lastHeight);
		}

		if (!UpdateConstantBuffer())
			return;

		// Execute passes
		globals::profiler->BeginPass("PostProcessing::MotionBlur");
		ExecuteVelocityPass();
		ExecuteHorizontalPass();
		ExecuteVerticalPass();
		ExecuteNeighborMaxPass();
		ExecuteBlurPass(inout_tex);
		globals::profiler->EndPass();
	} catch (const std::exception& e) {
		logger::error("Motion blur error: {}", e.what());
	} catch (...) {
		logger::error("Motion blur error: Unknown exception occurred");
	}
}

bool MotionBlur::CheckAndResizeResources(const TextureInfo& inout_tex)
{
	if (!inout_tex.tex) {
		logger::error("Motion blur error: Input texture is null in CheckAndResizeResources");
		return false;
	}

	try {
		// Get dimensions
		D3D11_TEXTURE2D_DESC texDesc;
		inout_tex.tex->GetDesc(&texDesc);
		const uint32_t width = texDesc.Width;
		const uint32_t height = texDesc.Height;
		const uint32_t newTileSize = ComputeTileSize(width);

		// Check if dimensions, format or tile size changed
		if (width == lastWidth && height == lastHeight && texDesc.Format == lastFormat && newTileSize == tileSize && blurOutputTexture)
			return false;

		// Update tracking
		lastWidth = width;
		lastHeight = height;
		lastFormat = texDesc.Format;
		tileSize = newTileSize;
		tileCountX = (width + tileSize - 1) / tileSize;
		tileCountY = (height + tileSize - 1) / tileSize;

		// Release previous resources
		velocityTexture = nullptr;
		horizontalPassTexture = nullptr;
		verticalPassTexture = nullptr;
		neighborMaxTexture = nullptr;
		blurOutputTexture = nullptr;

		try {
			// Blur vectors in pixels, full resolution and per tile
			D3D11_TEXTURE2D_DESC velocityDesc = {
				.Width = width,
				.Height = height,
				.MipLevels = 1,
				.ArraySize = 1,
				.Format = DXGI_FORMAT_R16G16_FLOAT,
				.SampleDesc = { 1, 0 },
				.Usage = D3D11_USAGE_DEFAULT,
				.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS,
				.CPUAccessFlags = 0,
				.MiscFlags = 0
			};

			D3D11_SHADER_RESOURCE_VIEW_DESC velocitySrvDesc = {
				.Format = velocityDesc.Format,
				.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
				.Texture2D = { .MostDetailedMip = 0, .MipLevels = 1 }
			};

			D3D11_UNORDERED_ACCESS_VIEW_DESC velocityUavDesc = {
				.Format = velocityDesc.Format,
				.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D,
				.Texture2D = { .MipSlice = 0 }
			};

			velocityTexture = eastl::make_unique<Texture2D>(velocityDesc, "MotionBlur::Velocity");
			velocityTexture->CreateSRV(velocitySrvDesc);
			velocityTexture->CreateUAV(velocityUavDesc);

			D3D11_TEXTURE2D_DESC horizontalDesc = velocityDesc;
			horizontalDesc.Width = tileCountX;
			horizontalPassTexture = eastl::make_unique<Texture2D>(horizontalDesc, "MotionBlur::HorizontalPass");
			horizontalPassTexture->CreateSRV(velocitySrvDesc);
			horizontalPassTexture->CreateUAV(velocityUavDesc);

			D3D11_TEXTURE2D_DESC tileDesc = horizontalDesc;
			tileDesc.Height = tileCountY;
			verticalPassTexture = eastl::make_unique<Texture2D>(tileDesc, "MotionBlur::VerticalPass");
			verticalPassTexture->CreateSRV(velocitySrvDesc);
			verticalPassTexture->CreateUAV(velocityUavDesc);

			neighborMaxTexture = eastl::make_unique<Texture2D>(tileDesc, "MotionBlur::NeighborMax");
			neighborMaxTexture->CreateSRV(velocitySrvDesc);
			neighborMaxTexture->CreateUAV(velocityUavDesc);

			// Create full-resolution output texture with format matching the input texture
			D3D11_TEXTURE2D_DESC blurDesc = texDesc;
			blurDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
			blurDesc.MiscFlags = 0;
			blurDesc.CPUAccessFlags = 0;
			blurDesc.Usage = D3D11_USAGE_DEFAULT;

			// Output texture views need to match its format
			D3D11_SHADER_RESOURCE_VIEW_DESC blurSrvDesc = {
				.Format = blurDesc.Format,
				.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
				.Texture2D = { .MostDetailedMip = 0, .MipLevels = 1 }
			};

			D3D11_UNORDERED_ACCESS_VIEW_DESC blurUavDesc = {
				.Format = blurDesc.Format,
				.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D,
				.Texture2D = { .MipSlice = 0 }
			};

			blurOutputTexture = eastl::make_unique<Texture2D>(blurDesc, "MotionBlur::BlurOutput");
			blurOutputTexture->CreateSRV(blurSrvDesc);
			blurOutputTexture->CreateUAV(blurUavDesc);

			if (auto context = globals::d3d::context; context && blurOutputTexture->uav) {
				const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
				context->ClearUnorderedAccessViewFloat(blurOutputTexture->uav.get(), clearColor);
			}
		} catch (const std::exception& e) {
			logger::error("Motion blur error creating textures: {}", e.what());
			velocityTexture = nullptr;
			horizontalPassTexture = nullptr;
			verticalPassTexture = nullptr;
			neighborMaxTexture = nullptr;
			blurOutputTexture = nullptr;
			lastWidth = lastHeight = 0;
			return false;
		}

		return true;
	} catch (const std::exception& e) {
		logger::error("Motion blur resource resize error: {}", e.what());
		return false;
	} catch (...) {
		logger::error("Motion blur resource resize error: Unknown exception occurred");
		return false;
	}
}

bool MotionBlur::UpdateConstantBuffer()
{
	if (!constantBuffer) {
		logger::error("Motion blur error: Constant buffer is invalid");
		return false;
	}

	float velocityScale = GetScaleValueFromPreset(settings.ScalePreset);
	if (const auto* cam = owner ? owner->GetActivePhysicalCameraState() : nullptr) {
		velocityScale = std::clamp(CinematicCamera::kMotionBlurReferenceScale * cam->ShutterAngleDeg / 180.0f, 10.0f, 800.0f);
	}

	// Motion vectors are written at render resolution when an upscaler is active
	float2 velocityTextureScale = { 1.0f, 1.0f };
	auto& upscaling = globals::features::upscaling;
	if (upscaling.loaded && upscaling.IsUpscalingActive()) {
		velocityTextureScale.x = std::clamp(upscaling.resolutionScale.x, 0.0f, 1.0f);
		velocityTextureScale.y = std::clamp(upscaling.resolutionScale.y, 0.0f, 1.0f);
	}

	// Camera-only reprojection for a static point, from the world camera: the last per-frame
	// constants mapped may belong to the first-person or another auxiliary camera.
	const auto& frameBuffer = upscaling.loaded && upscaling.worldCameraFrameValid ? upscaling.worldCameraFrame : globals::game::frameBufferCached;
	const auto& cameraPosition = frameBuffer.GetCameraPosAdjust();
	const auto& previousCameraPosition = frameBuffer.GetCameraPreviousPosAdjust();
	const float3 cameraDelta = { cameraPosition.x - previousCameraPosition.x, cameraPosition.y - previousCameraPosition.y, cameraPosition.z - previousCameraPosition.z };
	const float4x4 clipToPrevClip = frameBuffer.GetCameraViewProjUnjittered().Transpose().Invert() *
	                                float4x4::CreateTranslation(cameraDelta) *
	                                frameBuffer.GetCameraPreviousViewProjUnjittered().Transpose();

	// Legacy calibration: the blur length used to be |uv| * sqrt(300 * scale) pixels, which is
	// motion in pixels * sqrt(300 * scale) / 1920 on a 1920-wide screen. Other widths keep that
	// same share of the motion, so the blur no longer shrinks relative to the screen at 4K.
	const float activeWidth = static_cast<float>(dynamicWidth);
	const float motionToBlur = std::sqrt(CinematicCamera::kMotionBlurReferenceScale * velocityScale) / ReferenceWidth * std::clamp(settings.Strength, 0.0f, 2.0f);
	const float maxBlurPixels = std::clamp(settings.MaxBlurRadius, MinBlurRadius, MaxBlurRadiusLimit) * activeWidth / ReferenceWidth;

	motionBlurCB = {
		.ClipToPrevClip = clipToPrevClip,
		.Resolution = { static_cast<float>(lastWidth), static_cast<float>(lastHeight), static_cast<float>(dynamicWidth), static_cast<float>(dynamicHeight) },
		.VelocityParams = { motionToBlur, velocityTextureScale.x, velocityTextureScale.y, std::min(maxBlurPixels, static_cast<float>(tileSize)) },
		.Params = { ObjectMotionDeadZone * activeWidth / ReferenceWidth, FirstPersonMaxDepth, 0.0f, 0.0f },
		.Modes = { static_cast<uint32_t>(settings.Source), static_cast<uint32_t>(settings.Axes), static_cast<uint32_t>(settings.FirstPerson), tileSize },
		.Tiles = { tileCountX, tileCountY, static_cast<uint32_t>(std::clamp(settings.SampleCount, 4, 24) * 2), 0u }
	};

	try {
		constantBuffer->Update(motionBlurCB);
	} catch (const std::exception& e) {
		logger::error("Motion blur error updating constant buffer: {}", e.what());
		return false;
	}
	return true;
}

void MotionBlur::SetupComputePass(
	ID3D11ComputeShader* shader,
	ID3D11ShaderResourceView** srvs,
	uint32_t srvCount,
	ID3D11UnorderedAccessView* uav)
{
	auto context = globals::d3d::context;
	ID3D11Buffer* cb = constantBuffer->CB();
	context->CSSetShader(shader, nullptr, 0);
	context->CSSetShaderResources(0, srvCount, srvs);
	context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
	context->CSSetConstantBuffers(0, 1, &cb);
}

void MotionBlur::ClearComputeResources(uint32_t srvCount)
{
	auto context = globals::d3d::context;

	ID3D11ShaderResourceView* nullSRVs[8] = { nullptr };
	ID3D11UnorderedAccessView* nullUAV[1] = { nullptr };
	ID3D11Buffer* nullCB[1] = { nullptr };

	context->CSSetShaderResources(0, srvCount, nullSRVs);
	context->CSSetUnorderedAccessViews(0, 1, nullUAV, nullptr);
	context->CSSetConstantBuffers(0, 1, nullCB);
}

void MotionBlur::ExecuteVelocityPass()
{
	auto context = globals::d3d::context;
	auto renderer = globals::game::renderer;

	auto& motionVectorTex = renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMOTION_VECTOR];
	auto* depthSRV = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN].depthSRV;
	if (!motionVectorTex.SRV || !depthSRV || !velocityTexture->uav)
		return;

	// The first-person test linearises depth with the shared camera data
	ID3D11Buffer* sharedDataBuf = globals::state->sharedDataCB->CB();
	context->CSSetConstantBuffers(5, 1, &sharedDataBuf);

	ID3D11ShaderResourceView* srvs[] = { motionVectorTex.SRV, depthSRV };
	SetupComputePass(velocityPassShader.get(), srvs, 2, velocityTexture->uav.get());
	context->Dispatch((dynamicWidth + 7) / 8, (dynamicHeight + 7) / 8, 1);

	ClearComputeResources(2);
}

void MotionBlur::ExecuteHorizontalPass()
{
	auto context = globals::d3d::context;
	if (!velocityTexture->srv || !horizontalPassTexture || !horizontalPassTexture->uav)
		return;

	ID3D11ShaderResourceView* velocitySRV = velocityTexture->srv.get();
	SetupComputePass(horizontalPassShader.get(), &velocitySRV, 1, horizontalPassTexture->uav.get());

	// Output is [tiles x height]; only the active rows are reduced
	context->Dispatch((tileCountX + 7) / 8, (dynamicHeight + 7) / 8, 1);

	ClearComputeResources(1);
}

void MotionBlur::ExecuteVerticalPass()
{
	auto context = globals::d3d::context;
	if (!verticalPassTexture || !verticalPassTexture->uav || !horizontalPassTexture || !horizontalPassTexture->srv)
		return;

	ID3D11ShaderResourceView* horizontalSRV = horizontalPassTexture->srv.get();
	SetupComputePass(verticalPassShader.get(), &horizontalSRV, 1, verticalPassTexture->uav.get());

	// Output is [tiles x tiles]
	context->Dispatch((tileCountX + 7) / 8, (tileCountY + 7) / 8, 1);

	ClearComputeResources(1);
}

void MotionBlur::ExecuteNeighborMaxPass()
{
	auto context = globals::d3d::context;
	if (!verticalPassTexture || !verticalPassTexture->srv || !neighborMaxTexture || !neighborMaxTexture->uav)
		return;

	ID3D11ShaderResourceView* verticalPassSRV = verticalPassTexture->srv.get();
	SetupComputePass(neighborMaxPassShader.get(), &verticalPassSRV, 1, neighborMaxTexture->uav.get());

	context->Dispatch((tileCountX + 7) / 8, (tileCountY + 7) / 8, 1);

	ClearComputeResources(1);
}

void MotionBlur::ExecuteBlurPass(TextureInfo& inout_tex)
{
	auto context = globals::d3d::context;
	auto renderer = globals::game::renderer;

	auto* depthSRV = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN].depthSRV;
	if (!depthSRV || !velocityTexture->srv || !neighborMaxTexture || !neighborMaxTexture->srv || !blurOutputTexture->uav || !linearSampler)
		return;

	ID3D11SamplerState* sampler = linearSampler.get();
	context->CSSetSamplers(0, 1, &sampler);

	ID3D11Buffer* sharedDataBuf = globals::state->sharedDataCB->CB();
	context->CSSetConstantBuffers(5, 1, &sharedDataBuf);

	ID3D11ShaderResourceView* srvs[] = { inout_tex.srv, velocityTexture->srv.get(), neighborMaxTexture->srv.get(), depthSRV };
	SetupComputePass(blurPassShader.get(), srvs, 4, blurOutputTexture->uav.get());

	// Dispatch blur pass at dynamic resolution (full-screen blur)
	context->Dispatch((dynamicWidth + 7) / 8, (dynamicHeight + 7) / 8, 1);

	// Cleanup
	ClearComputeResources(4);
	ID3D11SamplerState* nullSampler = nullptr;
	context->CSSetSamplers(0, 1, &nullSampler);
	ID3D11Buffer* nullCB = nullptr;
	context->CSSetConstantBuffers(5, 1, &nullCB);
	context->CSSetShader(nullptr, nullptr, 0);

	// Set output
	if (blurOutputTexture->resource && blurOutputTexture->srv) {
		inout_tex = { blurOutputTexture->resource.get(), blurOutputTexture->srv.get() };
	}
}
