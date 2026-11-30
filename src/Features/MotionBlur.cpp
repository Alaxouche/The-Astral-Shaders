#include "MotionBlur.h"

#include "../I18n/I18n.h"
#include "Features/LinearLighting.h"
#include "Features/PostProcessing.h"
#include "Features/Upscaling.h"
#include "Globals.h"
#include "State.h"
#include "Util.h"
#include "Utils/ColorSpace.h"
#include "Utils/DebugSection.h"
#include "Utils/UI.h"

#include <cstdio>

#pragma warning(disable: 4324)

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	MotionBlur::Settings,
	Enabled,
	ScalePreset,
	FollowCinematicCamera,
	Strength,
	MaxBlurRadius,
	SampleCount,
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

float MotionBlur::GetScaleValueFromPreset(MotionScale preset)
{
	switch (preset) {
	case MotionScale::VeryShort:
		return 100.0f;
	case MotionScale::Short:
		return 200.0f;
	case MotionScale::Medium:
		return 300.0f;
	case MotionScale::Long:
		return 400.0f;
	case MotionScale::VeryLong:
		return 500.0f;
	default:
		return 300.0f;
	}
}

void MotionBlur::SetupResources()
{
	auto device = globals::d3d::device;

	D3D11_SAMPLER_DESC samplerDesc = {
		.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR,
		.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
		.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
		.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
		.ComparisonFunc = D3D11_COMPARISON_NEVER,
		.MinLOD = 0,
		.MaxLOD = D3D11_FLOAT32_MAX
	};
	DX::ThrowIfFailed(device->CreateSamplerState(&samplerDesc, linearSampler.put()));
	Util::SetResourceName(linearSampler.get(), "MotionBlur::LinearSampler");

	constantBuffer = eastl::make_unique<ConstantBuffer>(ConstantBufferDesc<MotionBlurConstantBuffer>(), "MotionBlur::Constants");

	CompileShaders();
}

bool MotionBlur::CompileShaders()
{
	if (shaderCompileFailed)
		return false;
	if (velocityPassShader && horizontalPassShader && verticalPassShader && neighborMaxPassShader && blurPassShader)
		return true;

	const auto compile = [](winrt::com_ptr<ID3D11ComputeShader>& a_shader, const wchar_t* a_path) {
		if (!a_shader)
			a_shader.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(a_path, {}, "cs_5_0")));
		return a_shader != nullptr;
	};

	const bool compiled =
		compile(velocityPassShader, L"Data\\Shaders\\MotionBlur\\motionblur_velocitypass.cs.hlsl") &&
		compile(horizontalPassShader, L"Data\\Shaders\\MotionBlur\\motionblur_horizontalpass.cs.hlsl") &&
		compile(verticalPassShader, L"Data\\Shaders\\MotionBlur\\motionblur_verticalpass.cs.hlsl") &&
		compile(neighborMaxPassShader, L"Data\\Shaders\\MotionBlur\\motionblur_neighborpass.cs.hlsl") &&
		compile(blurPassShader, L"Data\\Shaders\\MotionBlur\\motionblur_blurpass.cs.hlsl");

	if (!compiled) {
		// A partial set never dispatches; the effect stays off until the shader cache is cleared
		shaderCompileFailed = true;
		logger::error("[MotionBlur] Shader compilation failed, motion blur disabled");
	}
	return compiled;
}

void MotionBlur::ClearShaderCache()
{
	velocityPassShader = nullptr;
	horizontalPassShader = nullptr;
	verticalPassShader = nullptr;
	neighborMaxPassShader = nullptr;
	blurPassShader = nullptr;
	shaderCompileFailed = false;
	CompileShaders();
}

void MotionBlur::PostPostLoad()
{
	stl::write_vfunc<0x2, BSImagespaceShaderRefraction_SetupTechnique>(RE::VTABLE_BSImagespaceShaderRefraction[0]);
	logger::info("[MotionBlur] Installed hooks");
}

void MotionBlur::BSImagespaceShaderRefraction_SetupTechnique::thunk(RE::BSShader* a_shader, RE::BSShaderMaterial* a_material)
{
	globals::features::motionBlur.refractionRan = true;
	func(a_shader, a_material);
}

void MotionBlur::Reset()
{
	// Cleared per frame: the tonemap hook may not run (menus), and a stale flag would make the next
	// frame read the wrong buffer.
	refractionRan = false;
}

#define I18N_KEY_PREFIX "feature.motion_blur."

void MotionBlur::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("enabled"), "Enabled"), &settings.Enabled);

	ImGui::SeparatorText(T(TKEY("section_blur"), "Blur"));

	float shutterAngle = 0.0f;
	const float velocityScale = GetVelocityScale(&shutterAngle);
	const bool cinematic = shutterAngle > 0.0f;

	const char* presets[] = {
		T(TKEY("preset_very_short"), "Very Short"),
		T(TKEY("preset_short"), "Short"),
		T(TKEY("preset_medium"), "Medium"),
		T(TKEY("preset_long"), "Long"),
		T(TKEY("preset_very_long"), "Very Long")
	};
	{
		Util::DisableGuard disabled(cinematic);
		ImGui::Combo(T(TKEY("motion_length"), "Motion Length"), reinterpret_cast<int*>(&settings.ScalePreset), presets, IM_ARRAYSIZE(presets));
	}
	Util::HoverTip(T(TKEY("motion_length_tooltip"), "How long the blur is for a given motion, like a camera's shutter time."));

	ImGui::Checkbox(T(TKEY("follow_cinematic_camera"), "Follow Cinematic Camera"), &settings.FollowCinematicCamera);
	Util::HoverTip(T(TKEY("follow_cinematic_camera_tooltip"), "While Post Processing's Cinematic Camera is active, its shutter angle sets the motion length instead."));
	if (cinematic) {
		char scale[128];
		std::snprintf(scale, sizeof(scale), T(TKEY("effective_shutter_scale"), "Effective Velocity Scale (shutter %.0f°): %.0f"), shutterAngle, velocityScale);
		Util::SettingHint(scale, false);
	}

	ImGui::SliderFloat(T(TKEY("strength"), "Strength"), &settings.Strength, 0.0f, 2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	Util::HoverTip(T(TKEY("strength_tooltip"), "Multiplies the blur length set by Motion Length.\n0 turns the blur off, 2 doubles it."));

	ImGui::SliderFloat(T(TKEY("max_blur_length"), "Max Blur Length"), &settings.MaxBlurRadius, MinBlurRadius, MaxBlurRadiusLimit, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
	Util::HoverTip(T(TKEY("max_blur_length_tooltip"), "Longest blur, in pixels on a 1920-wide screen (other resolutions scale it).\nLonger allows stronger blur on fast motion but spreads the samples further apart."));

	ImGui::SliderInt(T(TKEY("samples"), "Samples"), &settings.SampleCount, 4, 24, "%d", ImGuiSliderFlags_AlwaysClamp);
	Util::HoverTip(T(TKEY("samples_tooltip"), "Sample count is doubled internally for smoother results.\nMore samples = better quality but slower performance"));

	ImGui::SeparatorText(T(TKEY("section_motion"), "Motion"));

	const char* sources[] = {
		T(TKEY("source_camera_and_objects"), "Camera + Objects"),
		T(TKEY("source_objects_only"), "Objects Only"),
		T(TKEY("source_camera_only"), "Camera Only")
	};
	ImGui::Combo(T(TKEY("source"), "Motion Source"), reinterpret_cast<int*>(&settings.Source), sources, IM_ARRAYSIZE(sources));
	Util::HoverTip(T(TKEY("source_tooltip"), "Camera + Objects: blur from everything that moves on screen.\nObjects Only: blur moving characters, creatures and props, but not the world when the camera turns or travels.\nCamera Only: blur the whole scene from camera movement and ignore what moves by itself."));

	const char* axes[] = {
		T(TKEY("axes_both"), "Both"),
		T(TKEY("axes_horizontal"), "Horizontal Only"),
		T(TKEY("axes_vertical"), "Vertical Only")
	};
	ImGui::Combo(T(TKEY("axes"), "Blur Direction"), reinterpret_cast<int*>(&settings.Axes), axes, IM_ARRAYSIZE(axes));
	Util::HoverTip(T(TKEY("axes_tooltip"), "Screen axes the blur may follow. Horizontal Only keeps looking up and down sharp; Vertical Only keeps turning sideways sharp."));

	const char* cameras[] = {
		T(TKEY("cameras_both"), "First and Third Person"),
		T(TKEY("cameras_first_person"), "First Person Only"),
		T(TKEY("cameras_third_person"), "Third Person Only")
	};
	ImGui::Combo(T(TKEY("cameras"), "Active In"), reinterpret_cast<int*>(&settings.Cameras), cameras, IM_ARRAYSIZE(cameras));
	Util::HoverTip(T(TKEY("cameras_tooltip"), "Camera views that get motion blur. Third person also covers the other non-first-person cameras (free camera, mounts, furniture, kill moves)."));

	const char* firstPerson[] = {
		T(TKEY("first_person_own_motion"), "Own Motion"),
		T(TKEY("first_person_sharp"), "Keep Sharp")
	};
	ImGui::Combo(T(TKEY("first_person"), "First-Person Arms"), reinterpret_cast<int*>(&settings.FirstPerson), firstPerson, IM_ARRAYSIZE(firstPerson));
	Util::HoverTip(T(TKEY("first_person_tooltip"), "Own Motion: the first-person arms and weapon blur only from their animation (weapon swings), never from turning the camera they are attached to.\nKeep Sharp: never blur them."));
}

void MotionBlur::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;

	const char* views[] = {
		T(TKEY("debug_view_off"), "Off"),
		T(TKEY("debug_view_vectors"), "Blur Vectors"),
		T(TKEY("debug_view_tiles"), "Tile Max")
	};
	ImGui::Combo(T(TKEY("debug_view"), "Debug View"), reinterpret_cast<int*>(&debugView), views, IM_ARRAYSIZE(views));
	Util::HoverTip(T(TKEY("debug_view_tooltip"), "Replaces the image with the blur vectors (colour = direction, brightness = length). Not saved."));

	const char* reason = T(TKEY("debug_skip_none"), "running");
	switch (lastSkip) {
	case SkipReason::Disabled:
		reason = T(TKEY("debug_skip_disabled"), "off (disabled or zero strength)");
		break;
	case SkipReason::CameraView:
		reason = T(TKEY("debug_skip_camera"), "off (camera view excluded by Active In)");
		break;
	case SkipReason::Menu:
		reason = T(TKEY("debug_skip_menu"), "off (menu or interface render)");
		break;
	case SkipReason::NoWorld:
		reason = T(TKEY("debug_skip_world"), "off (no world rendered this frame)");
		break;
	case SkipReason::Shaders:
		reason = T(TKEY("debug_skip_shaders"), "off (shaders failed to compile)");
		break;
	case SkipReason::Resources:
		reason = T(TKEY("debug_skip_resources"), "off (scene, depth or motion vectors unavailable)");
		break;
	default:
		break;
	}
	ImGui::Text(T(TKEY("debug_state"), "State: %s"), reason);
	ImGui::Text(T(TKEY("debug_resolution"), "Target: %ux%u, active: %ux%u"), lastWidth, lastHeight, dynamicWidth, dynamicHeight);
	ImGui::Text(T(TKEY("debug_tiles"), "Tiles: %ux%u of %u px"), tileCountX, tileCountY, tileSize);
	ImGui::Text(T(TKEY("debug_velocity"), "Motion to blur: %.4f, max blur: %.1f px, motion-vector scale: %.3f x %.3f"),
		motionBlurCB.VelocityParams.x, motionBlurCB.VelocityParams.w, motionBlurCB.VelocityParams.y, motionBlurCB.VelocityParams.z);
	ImGui::Text("%s", lastSceneTarget == RE::RENDER_TARGET::kMAIN_COPY ? T(TKEY("debug_scene_copy"), "Scene buffer: main copy (refraction)") : T(TKEY("debug_scene_main"), "Scene buffer: main"));
	ImGui::Text("%s", lastUsedWorldCamera ? T(TKEY("debug_camera_world"), "Camera reprojection: world camera") : T(TKEY("debug_camera_fallback"), "Camera reprojection: last mapped camera (fallback)"));
	ImGui::Text(T(TKEY("debug_gamma"), "Blend gamma: %.2f"), motionBlurCB.Params.z);

	BUFFER_VIEWER_NODE_TITLE(velocityTexture, T(TKEY("debug_buffer_velocity"), "Blur vectors"), 0.25f)
	BUFFER_VIEWER_NODE_TITLE(neighborMaxTexture, T(TKEY("debug_buffer_tiles"), "Neighbour max tiles"), 4.0f)
}

void MotionBlur::LoadSettings(json& o_json)
{
	try {
		settings = o_json;
	} catch (const json::exception& e) {
		logger::warn("[MotionBlur] Invalid settings, using defaults: {}", e.what());
		settings = {};
	}

	const Settings defaults{};
	auto sanitize = [](float& a_value, float a_default, float a_min, float a_max) {
		a_value = std::clamp(std::isfinite(a_value) ? a_value : a_default, a_min, a_max);
	};
	sanitize(settings.Strength, defaults.Strength, 0.0f, 2.0f);
	sanitize(settings.MaxBlurRadius, defaults.MaxBlurRadius, MinBlurRadius, MaxBlurRadiusLimit);
	settings.SampleCount = std::clamp(settings.SampleCount, 4, 24);
	settings.ScalePreset = ValidEnum(settings.ScalePreset, 5, defaults.ScalePreset);
	settings.Source = ValidEnum(settings.Source, 3, defaults.Source);
	settings.Axes = ValidEnum(settings.Axes, 3, defaults.Axes);
	settings.Cameras = ValidEnum(settings.Cameras, 3, defaults.Cameras);
	settings.FirstPerson = ValidEnum(settings.FirstPerson, 2, defaults.FirstPerson);
}

void MotionBlur::SaveSettings(json& o_json)
{
	o_json = settings;
}

void MotionBlur::RestoreDefaultSettings()
{
	settings = {};
}

#undef I18N_KEY_PREFIX

float MotionBlur::GetVelocityScale(float* a_shutterAngle) const
{
	if (a_shutterAngle)
		*a_shutterAngle = 0.0f;

	auto& postProcessing = globals::features::postProcessing;
	if (settings.FollowCinematicCamera && postProcessing.loaded && postProcessing.IsPipelineRunning()) {
		if (const auto* cam = postProcessing.GetActivePhysicalCameraState()) {
			if (a_shutterAngle)
				*a_shutterAngle = cam->ShutterAngleDeg;
			return std::clamp(ReferenceVelocityScale * cam->ShutterAngleDeg / 180.0f, 10.0f, 800.0f);
		}
	}
	return GetScaleValueFromPreset(settings.ScalePreset);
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

void MotionBlur::DrawBeforeTonemap(RE::RENDER_TARGET a_input)
{
	auto* state = globals::state;
	const bool sceneTargetFromRefraction = refractionRan;
	refractionRan = false;

	// The tonemap pass also runs for interface renders (inventory models, menus); blur the world frame once
	if (state->permutationData.RenderToUI || state->IsMainOrLoadingMenuOpen()) {
		lastSkip = SkipReason::Menu;
		return;
	}
	if (lastDrawnFrame == state->frameCount)
		return;
	lastDrawnFrame = state->frameCount;

	if (!settings.Enabled || settings.Strength <= 0.0f) {
		lastSkip = SkipReason::Disabled;
		return;
	}
	if (!IsCameraViewAllowed()) {
		lastSkip = SkipReason::CameraView;
		return;
	}
	if (!state->WorldRenderedThisFrame()) {
		lastSkip = SkipReason::NoWorld;
		return;
	}
	if (!CompileShaders()) {
		lastSkip = SkipReason::Shaders;
		return;
	}

	auto renderer = globals::game::renderer;
	auto context = globals::d3d::context;
	auto& renderTargets = renderer->GetRuntimeData().renderTargets;

	// Refraction routes the scene through kMAIN_COPY without the tonemap input reflecting it
	const bool useMainCopy = sceneTargetFromRefraction || a_input == RE::RENDER_TARGETS::kMAIN_COPY;
	const auto sceneTarget = useMainCopy ? RE::RENDER_TARGETS::kMAIN_COPY : RE::RENDER_TARGETS::kMAIN;
	auto& scene = renderTargets[sceneTarget];
	auto& motionVectors = renderTargets[RE::RENDER_TARGETS::kMOTION_VECTOR];
	auto* depthSRV = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN].depthSRV;
	if (!scene.texture || !scene.SRV || !motionVectors.SRV || !depthSRV || !constantBuffer || !linearSampler) {
		lastSkip = SkipReason::Resources;
		return;
	}

	D3D11_SHADER_RESOURCE_VIEW_DESC sceneSrvDesc;
	scene.SRV->GetDesc(&sceneSrvDesc);
	if (sceneSrvDesc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || !CheckAndResizeResources(scene.texture, sceneSrvDesc.Format)) {
		lastSkip = SkipReason::Resources;
		return;
	}
	lastSceneTarget = sceneTarget;

	// Dispatch only over the area the frame covers; after the upscaler the ratios are back to 1
	float2 res = Util::ConvertToDynamic(float2{ static_cast<float>(lastWidth), static_cast<float>(lastHeight) });
	dynamicWidth = std::clamp(static_cast<uint32_t>(res.x), 1u, lastWidth);
	dynamicHeight = std::clamp(static_cast<uint32_t>(res.y), 1u, lastHeight);

	if (!UpdateConstantBuffer()) {
		lastSkip = SkipReason::Resources;
		return;
	}

	// ISRefraction may still have the scene bound as a render target; D3D11 would null its SRV
	context->OMSetRenderTargets(0, nullptr, nullptr);
	globals::game::stateUpdateFlags->set(RE::BSGraphics::ShaderFlags::DIRTY_RENDERTARGET);

	state->BeginPerfEvent("Motion Blur");
	globals::profiler->BeginPass("MotionBlur");
	ExecutePasses(scene.SRV, motionVectors.SRV, depthSRV);
	// Only the active area was written; the rest of the scene target stays as it was
	const D3D11_BOX activeBox = { 0, 0, 0, dynamicWidth, dynamicHeight, 1 };
	context->CopySubresourceRegion(scene.texture, 0, 0, 0, 0, blurOutputTexture->resource.get(), 0, &activeBox);
	globals::profiler->EndPass();
	state->EndPerfEvent();

	lastSkip = SkipReason::None;
}

bool MotionBlur::CheckAndResizeResources(ID3D11Texture2D* a_scene, DXGI_FORMAT a_format)
{
	D3D11_TEXTURE2D_DESC sceneDesc;
	a_scene->GetDesc(&sceneDesc);
	if (sceneDesc.SampleDesc.Count != 1 || sceneDesc.ArraySize != 1)
		return false;

	const uint32_t width = sceneDesc.Width;
	const uint32_t height = sceneDesc.Height;
	const uint32_t newTileSize = ComputeTileSize(width);
	if (width == lastWidth && height == lastHeight && sceneDesc.Format == lastFormat && newTileSize == tileSize && blurOutputTexture)
		return true;

	velocityTexture = nullptr;
	horizontalPassTexture = nullptr;
	verticalPassTexture = nullptr;
	neighborMaxTexture = nullptr;
	blurOutputTexture = nullptr;
	lastWidth = lastHeight = 0;

	try {
		tileSize = newTileSize;
		tileCountX = (width + tileSize - 1) / tileSize;
		tileCountY = (height + tileSize - 1) / tileSize;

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

		// Same layout as the scene so the result copies straight back into it
		D3D11_TEXTURE2D_DESC blurDesc = sceneDesc;
		blurDesc.MipLevels = 1;
		blurDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		blurDesc.MiscFlags = 0;
		blurDesc.CPUAccessFlags = 0;
		blurDesc.Usage = D3D11_USAGE_DEFAULT;
		if (sceneDesc.MipLevels != 1)
			throw std::runtime_error("scene target has mips");

		D3D11_SHADER_RESOURCE_VIEW_DESC blurSrvDesc = {
			.Format = a_format,
			.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
			.Texture2D = { .MostDetailedMip = 0, .MipLevels = 1 }
		};
		D3D11_UNORDERED_ACCESS_VIEW_DESC blurUavDesc = {
			.Format = a_format,
			.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D,
			.Texture2D = { .MipSlice = 0 }
		};

		blurOutputTexture = eastl::make_unique<Texture2D>(blurDesc, "MotionBlur::BlurOutput");
		blurOutputTexture->CreateSRV(blurSrvDesc);
		blurOutputTexture->CreateUAV(blurUavDesc);
	} catch (const std::exception& e) {
		logger::error("[MotionBlur] Failed to create textures for {}x{} format {}: {}", width, height, static_cast<int>(sceneDesc.Format), e.what());
		velocityTexture = nullptr;
		horizontalPassTexture = nullptr;
		verticalPassTexture = nullptr;
		neighborMaxTexture = nullptr;
		blurOutputTexture = nullptr;
		return false;
	}

	lastWidth = width;
	lastHeight = height;
	lastFormat = sceneDesc.Format;
	return true;
}

bool MotionBlur::UpdateConstantBuffer()
{
	const float velocityScale = GetVelocityScale();

	// Motion vectors are written at render resolution when an upscaler is active
	float2 velocityTextureScale = { 1.0f, 1.0f };
	auto& upscaling = globals::features::upscaling;
	if (upscaling.loaded && upscaling.IsUpscalingActive()) {
		velocityTextureScale.x = std::clamp(upscaling.resolutionScale.x, 0.0f, 1.0f);
		velocityTextureScale.y = std::clamp(upscaling.resolutionScale.y, 0.0f, 1.0f);
	}

	// Camera-only reprojection for a static point, from the world camera: the last per-frame
	// constants mapped may belong to the first-person or another auxiliary camera.
	lastUsedWorldCamera = upscaling.loaded && upscaling.worldCameraFrameValid;
	const auto& frameBuffer = lastUsedWorldCamera ? upscaling.worldCameraFrame : globals::game::frameBufferCached;
	const auto& cameraPosition = frameBuffer.GetCameraPosAdjust();
	const auto& previousCameraPosition = frameBuffer.GetCameraPreviousPosAdjust();
	const float3 cameraDelta = { cameraPosition.x - previousCameraPosition.x, cameraPosition.y - previousCameraPosition.y, cameraPosition.z - previousCameraPosition.z };
	const float4x4 clipToPrevClip = frameBuffer.GetCameraViewProjUnjittered().Transpose().Invert() *
	                                float4x4::CreateTranslation(cameraDelta) *
	                                frameBuffer.GetCameraPreviousViewProjUnjittered().Transpose();

	// Calibration: the blur length is motion in pixels * sqrt(300 * scale) / 1920 on a 1920-wide
	// screen. Other widths keep that same share of the motion.
	const float activeWidth = static_cast<float>(dynamicWidth);
	const float motionToBlur = std::sqrt(ReferenceVelocityScale * velocityScale) / ReferenceWidth * std::clamp(settings.Strength, 0.0f, 2.0f);
	const float maxBlurPixels = std::clamp(settings.MaxBlurRadius, MinBlurRadius, MaxBlurRadiusLimit) * activeWidth / ReferenceWidth;

	// Without Linear Lighting the scene is still in the game's gamma here
	const float gamma = globals::features::linearLighting.IsLinearLightingActive() ? 1.0f : Util::ColorSpace::GAME_GAMMA;

	motionBlurCB = {
		.ClipToPrevClip = clipToPrevClip,
		.Resolution = { static_cast<float>(lastWidth), static_cast<float>(lastHeight), static_cast<float>(dynamicWidth), static_cast<float>(dynamicHeight) },
		.VelocityParams = { motionToBlur, velocityTextureScale.x, velocityTextureScale.y, std::min(maxBlurPixels, static_cast<float>(tileSize)) },
		.Params = { ObjectMotionDeadZone * activeWidth / ReferenceWidth, FirstPersonMaxDepth, gamma, 0.0f },
		.Modes = { static_cast<uint32_t>(settings.Source), static_cast<uint32_t>(settings.Axes), static_cast<uint32_t>(settings.FirstPerson), tileSize },
		.Tiles = { tileCountX, tileCountY, static_cast<uint32_t>(std::clamp(settings.SampleCount, 4, 24) * 2), static_cast<uint32_t>(debugView) }
	};

	try {
		constantBuffer->Update(motionBlurCB);
	} catch (const std::exception& e) {
		logger::error("[MotionBlur] Failed to update constant buffer: {}", e.what());
		return false;
	}
	return true;
}

void MotionBlur::SetupComputePass(ID3D11ComputeShader* shader, ID3D11ShaderResourceView** srvs, uint32_t srvCount, ID3D11UnorderedAccessView* uav)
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
	ID3D11ShaderResourceView* nullSRVs[4] = {};
	ID3D11UnorderedAccessView* nullUAV = nullptr;
	context->CSSetShaderResources(0, srvCount, nullSRVs);
	context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
}

void MotionBlur::ExecutePasses(ID3D11ShaderResourceView* a_sceneSRV, ID3D11ShaderResourceView* a_motionSRV, ID3D11ShaderResourceView* a_depthSRV)
{
	auto context = globals::d3d::context;

	// The first-person test and the depth comparisons linearise depth with the shared camera data
	ID3D11Buffer* sharedDataBuf = globals::state->sharedDataCB->CB();
	context->CSSetConstantBuffers(5, 1, &sharedDataBuf);
	ID3D11SamplerState* sampler = linearSampler.get();
	context->CSSetSamplers(0, 1, &sampler);

	{
		ID3D11ShaderResourceView* srvs[] = { a_motionSRV, a_depthSRV };
		SetupComputePass(velocityPassShader.get(), srvs, 2, velocityTexture->uav.get());
		context->Dispatch((dynamicWidth + 7) / 8, (dynamicHeight + 7) / 8, 1);
		ClearComputeResources(2);
	}
	{
		// [tiles x height]; only the active rows are reduced
		ID3D11ShaderResourceView* srv = velocityTexture->srv.get();
		SetupComputePass(horizontalPassShader.get(), &srv, 1, horizontalPassTexture->uav.get());
		context->Dispatch((tileCountX + 7) / 8, (dynamicHeight + 7) / 8, 1);
		ClearComputeResources(1);
	}
	{
		ID3D11ShaderResourceView* srv = horizontalPassTexture->srv.get();
		SetupComputePass(verticalPassShader.get(), &srv, 1, verticalPassTexture->uav.get());
		context->Dispatch((tileCountX + 7) / 8, (tileCountY + 7) / 8, 1);
		ClearComputeResources(1);
	}
	{
		ID3D11ShaderResourceView* srv = verticalPassTexture->srv.get();
		SetupComputePass(neighborMaxPassShader.get(), &srv, 1, neighborMaxTexture->uav.get());
		context->Dispatch((tileCountX + 7) / 8, (tileCountY + 7) / 8, 1);
		ClearComputeResources(1);
	}
	{
		ID3D11ShaderResourceView* srvs[] = { a_sceneSRV, velocityTexture->srv.get(), neighborMaxTexture->srv.get(), a_depthSRV };
		SetupComputePass(blurPassShader.get(), srvs, 4, blurOutputTexture->uav.get());
		context->Dispatch((dynamicWidth + 7) / 8, (dynamicHeight + 7) / 8, 1);
		ClearComputeResources(4);
	}

	ID3D11SamplerState* nullSampler = nullptr;
	context->CSSetSamplers(0, 1, &nullSampler);
	ID3D11Buffer* nullCBs[1] = {};
	context->CSSetConstantBuffers(0, 1, nullCBs);
	context->CSSetConstantBuffers(5, 1, nullCBs);
	context->CSSetShader(nullptr, nullptr, 0);
}
