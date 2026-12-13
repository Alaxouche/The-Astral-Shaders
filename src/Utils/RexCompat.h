#pragma once

// Astral Shaders: CommonLib 19 wraps the engine's D3D pointers in REX proxy types and converts them with
// REX::W32::AsReal / AsW32 / CastTo, and renames REX::EnumSet to REX::TEnumSet. This fork stays on an older
// CommonLib whose members already hold the real pointers, so code synced from Bottle and upstream resolves
// the conversions to the identity, or to a cast where the old CommonLib names a buffer with its own
// forward-declared type.

namespace REX
{
	/** @brief CommonLib 19's name for EnumSet. */
	template <class E, class U = std::underlying_type_t<E>>
	using TEnumSet = EnumSet<E, U>;
}

namespace REX::W32
{
	/** @brief The engine pointer is already the SDK pointer on this CommonLib. */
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

	/** @brief Engine members already hold the SDK pointer on this CommonLib, so storing one needs no conversion. */
	template <class T>
	constexpr T* AsW32(T* a_pointer) noexcept
	{
		return a_pointer;
	}

	/** @brief Explicit cast for a type-erased source, as CommonLib 19 spells it. */
	template <class To, class From>
	To* CastTo(From* a_pointer) noexcept
	{
		return reinterpret_cast<To*>(a_pointer);
	}
}
