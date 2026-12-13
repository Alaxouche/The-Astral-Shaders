#pragma once

#include "ExtendedEffect.h"

class ENBAdaptation : public EffectBase
{
public:
	virtual std::string GetName() const override { return "enbadaptation.fx"; }

	virtual void Execute() override;
	virtual void UpdateEffectVariables() override;

	/** @brief Releases the interior adaptation shader so it recompiles on the next frame it is needed. */
	void ClearShaderCache();

	/** @brief The adaptation texture the latest Execute wrote, or nullptr if it did not write one. */
	ID3D11ShaderResourceView* GetOutputSRV() const;

	TextureManager::Texture textureCurrent;

	/**
	 * @brief Brightness factor for fire and light-sprite effects while Steady Exposure holds the exposure up: the
	 * preset's adaptation target with the capped luminance over its target with the full luminance (at most 1).
	 * Emitters scaled by it reach the screen as bright as the preset's own adaptation would show them, so a fire keeps
	 * its colour instead of clipping to white while the room around it stays bright. 1 when Steady Exposure is off.
	 */
	static float GetEmitterCompensation() { return emitterCompensation; }

protected:
	void CreateEffectTextures() override;

private:
	/** @brief Names of the adaptation ping-pong pair for this frame: (previous, output). */
	static std::pair<const char*, const char*> GetTextureNames();

	const char* outputTextureName = nullptr;

	// Two float4s: already a whole number of 16-byte registers, so no alignas (it would pad the effect object)
	struct InteriorCB
	{
		float4 Parameters;  // min, max, sensitivity, time factor
		float4 Options;     // x: clamp to min/max
	};

	/**
	 * @brief Interior adaptation in place of the preset's Draw pass, from the interior values (UseInteriorValues).
	 * @return False when the shader or its buffer is unavailable; the preset's pass then runs.
	 */
	bool DrawInteriorAdaptation(ID3D11ShaderResourceView* a_current, ID3D11ShaderResourceView* a_previous, TextureManager::Texture& a_target);

	/**
	 * @brief Caps every cell of the preset's 16x16 luminance at Steady Exposure's headroom over the frame's geometric mean,
	 * so the sun or a fire cannot pull the adaptation (and with it the whole frame) down.
	 * @return The capped luminance, or nullptr when the pass is unavailable; the preset's luminance is then used as is.
	 */
	ID3D11ShaderResourceView* DrawSteadyExposure(ID3D11ShaderResourceView* a_current);

	/** @brief Draws a full-screen pass with the effect manager's quad into a_target. */
	void DrawFullscreen(ID3D11PixelShader* a_shader, ID3D11ShaderResourceView* const* a_srvs, UINT a_srvCount, ID3D11Buffer* a_cb, TextureManager::Texture& a_target, const char* a_passName);

	ID3D11PixelShader* interiorPS = nullptr;
	bool interiorPSFailed = false;
	winrt::com_ptr<ID3D11Buffer> interiorCB;

	TextureManager::Texture textureSteady;

	/** @brief Copies this frame's full and capped luminance to staging and folds the copy from two frames ago into emitterCompensation. */
	void UpdateEmitterCompensation(bool a_steady);

	static constexpr uint32_t kReadbackFrames = 3;
	winrt::com_ptr<ID3D11Texture2D> readbackFull[kReadbackFrames];
	winrt::com_ptr<ID3D11Texture2D> readbackSteady[kReadbackFrames];
	bool readbackValid[kReadbackFrames] = {};
	uint32_t readbackFrame = 0;
	static inline float emitterCompensation = 1.0f;
	ID3D11PixelShader* steadyPS = nullptr;
	bool steadyPSFailed = false;
	winrt::com_ptr<ID3D11Buffer> steadyCB;
	bool interiorActive = false;  // set by UpdateEffectVariables: indoors with UseInteriorValues on
	InteriorCB interiorValues{};

	/** @brief Setting IDs of one set of adaptation values ([ADAPTATION] in enbseries.ini). */
	struct ValueIDs
	{
		uint32_t forceMinMax = 0xFFFFFFFF;
		uint32_t time = 0xFFFFFFFF;
		uint32_t min = 0xFFFFFFFF;
		uint32_t max = 0xFFFFFFFF;
		uint32_t sensitivity = 0xFFFFFFFF;
	};
	ValueIDs exterior;
	ValueIDs interior;  // the *Interior keys, used indoors when UseInteriorValues is on
	uint32_t idUseInterior = 0xFFFFFFFF;
	bool idsCached = false;
};
