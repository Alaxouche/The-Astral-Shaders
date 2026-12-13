#pragma once

#include "SkinFlowAPI.h"

class SkinFlowBridge
{
public:
	static constexpr uint32_t kTextureSlot = 117;
	static constexpr uint32_t kWaterSlot = 118;

	struct Params
	{
		float4 params;
		float4 look;
	};

	Params Bind(ID3D11DeviceContext* a_context, RE::BSRenderPass* a_pass);

	bool Available();

	void DrawSettings();

private:
	void Resolve();

	struct IniValues
	{
		bool enabled = true;
		int debugView = 0;
		int maxResolution = 1024;
		int maxSurfaces = 48;
		int statsInterval = 600;
		float amount = 0.3f;
		float dropSize = 0.68f;
		float sheen = 0.45f;
		float sweatRate = 0.28f;
		float poreShare = 0.03f;
		float runSpeed = 0.7f;
		float evaporation = 0.05f;
		float residual = 0.015f;
		float cellSize = 0.18f;
		bool connectSeams = true;
	};

	bool LoadIni();
	bool SaveIni();

	bool resolved = false;
	SkinFlow_GetSurface_t getSurface = nullptr;
	uint32_t apiVersion = 0;
	IniValues ini{};
	bool iniTried = false;
	bool iniLoaded = false;
	std::string iniMessage;
};
