#include "NeuralRenderingMenu.h"

#include "Upscaling.h"

#define I18N_KEY_PREFIX "feature.neural_rendering."

void NeuralRenderingMenu::DrawSettings()
{
	auto& upscaling = globals::features::upscaling;
	if (!upscaling.loaded) {
		ImGui::TextWrapped("%s", T(TKEY("needs_upscaling"), "Neural Rendering runs inside Upscaling: install and enable Upscaling to use it."));
		return;
	}
	upscaling.DrawNeuralRenderingSettings();
}

void NeuralRenderingMenu::RestoreDefaultSettings()
{
	globals::features::upscaling.RestoreNeuralRenderingDefaults();
}

#undef I18N_KEY_PREFIX
