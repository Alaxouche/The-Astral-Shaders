#pragma once

#include <cstdint>

struct ID3D11ShaderResourceView;
namespace RE
{
	class BSRenderPass;
}

#define SKINFLOW_API_VERSION 4u

enum class SkinFlowView : std::uint32_t
{
	kSweat = 0,
	kGravity = 1,
	kWater = 2,
};

struct SkinFlowLook
{
	float dropSize = 0.8f;
	float sheen = 1.0f;
};

struct SkinFlowSurface
{
	ID3D11ShaderResourceView* srv = nullptr;
	ID3D11ShaderResourceView* water = nullptr;
	float amount = 0.0f;
	float uvScale = 0.0f;
	SkinFlowView view = SkinFlowView::kSweat;
	SkinFlowLook look{};
};

extern "C"
{
	using SkinFlow_GetApiVersion_t = std::uint32_t (*)();
	using SkinFlow_GetSurface_t = bool (*)(RE::BSRenderPass* a_pass, SkinFlowSurface* a_out);
}
