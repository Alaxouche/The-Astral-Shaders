#pragma once

// Astral Shaders: names Open Shaders code expects from its own infrastructure (CommonLibVR, VR runtime), mapped onto
// this fork. The fork is flat-screen only, so everything per eye resolves to the one view.

namespace globals::game
{
	/** @brief This fork has no VR runtime. */
	inline constexpr bool isVR = false;
}

namespace Util
{
	/** @brief Open Shaders unwraps CommonLib's proxied D3D pointers here; this fork's are the real ones. */
	template <class T>
	constexpr T* AsReal(T* a_pointer) noexcept
	{
		return a_pointer;
	}

	/** @brief CommonLib's REX buffer type and the SDK's describe the same COM object. */
	inline ::ID3D11Buffer* AsReal(REX::W32::ID3D11Buffer* a_pointer) noexcept
	{
		return reinterpret_cast<::ID3D11Buffer*>(a_pointer);
	}

	/** @brief CommonLib's forward-declared RE buffer type is the SDK's buffer. */
	inline ::ID3D11Buffer* AsReal(RE::ID3D11Buffer* a_pointer) noexcept
	{
		return reinterpret_cast<::ID3D11Buffer*>(a_pointer);
	}

	/** @brief Case-insensitive (ASCII) test that @p a_text contains @p a_needle; an empty needle is always found. */
	inline bool IContains(std::string_view a_text, std::string_view a_needle)
	{
		return std::search(a_text.begin(), a_text.end(), a_needle.begin(), a_needle.end(), [](char a, char b) {
			return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
		}) != a_text.end() ||
		       a_needle.empty();
	}

	/** @brief Views rendered per eye: one here. */
	inline constexpr uint32_t EyeCount() noexcept
	{
		return 1u;
	}

	RE::NiPoint3 GetEyePosition();

	/** @brief Open Shaders' per-eye eye position; the one eye is the camera. */
	inline RE::NiPoint3 GetEyePosition(int)
	{
		return GetEyePosition();
	}

	/** @brief Release a raw D3D11 COM pointer if non-null, then null it. */
	template <typename T>
	inline void SafeRelease(T*& a_pointer)
	{
		if (a_pointer) {
			a_pointer->Release();
			a_pointer = nullptr;
		}
	}

	/** @brief SafeRelease every element of a fixed-size array of raw D3D11 COM pointers. */
	template <typename T, size_t N>
	inline void SafeReleaseArray(T* (&a_array)[N])
	{
		for (size_t i = 0; i < N; ++i)
			SafeRelease(a_array[i]);
	}
}

namespace RE::BSGraphics
{
	/** @brief Commits the renderer's pending shadow-state changes to the device (Open Shaders' CommonLib wrapper). */
	inline void SetDirtyStates(bool a_isCompute)
	{
		using func_t = void (*)(bool);
		static REL::Relocation<func_t> func{ REL::RelocationID(75580, 77386) };
		func(a_isCompute);
	}
}

#ifndef GET_INSTANCE_MEMBER
/** @brief CommonLibVR's accessor macro: binds a reference to a runtime member of a game object. */
#	define GET_INSTANCE_MEMBER(a_value, a_source) auto& a_value = (a_source)->GetRuntimeData().a_value;
#endif
