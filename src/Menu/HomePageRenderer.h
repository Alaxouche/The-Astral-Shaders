#pragma once

/**
 * @brief The Home dashboard: a grid of cards (status, performance, presets, shader cache, GPU, game) and the
 * project links, modelled on Open Shaders' Home page but built on this fork's own data sources.
 */
class HomePageRenderer
{
public:
	/** @brief Renders the Home page into the menu's right panel. */
	static void RenderHomePage();
};
