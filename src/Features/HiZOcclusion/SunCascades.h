#pragma once

// port of faster shadows by asciimov (mit)

namespace SunCascades
{
	void Install(bool a_firstRegistrationHooked);
	void Reset();
	void Record(RE::NiAVObject* a_object);
	bool Installed();
	/** @brief Sun cascade draws left out last frame for being smaller than the tiny-caster threshold. */
	std::uint32_t SmallCastersSkipped();
}
