#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

/**
 * Non-cryptographic 128-bit content hashing, with the API of Open Shaders' Util::ContentHash.
 *
 * Open Shaders uses XXH3-128, which this fork does not link; two FNV-1a 64-bit lanes with distinct
 * offset bases stand in. Callers only compare hashes produced in the same session (Tree Wind's shape
 * signatures), so the different values are of no consequence.
 */
namespace Util::ContentHash
{
	struct Hash128
	{
		uint64_t high = 0;
		uint64_t low = 0;

		bool operator==(const Hash128&) const = default;

		/** @brief 32 lowercase hex digits, high word first. */
		std::string ToHex() const
		{
			return std::format("{:016x}{:016x}", high, low);
		}
	};

	/** @brief Hashes a byte range. */
	inline Hash128 HashBytes(const void* a_data, size_t a_size)
	{
		constexpr uint64_t kPrime = 0x100000001b3ull;
		uint64_t high = 0xcbf29ce484222325ull;
		uint64_t low = 0x84222325cbf29ce4ull;
		const auto* bytes = static_cast<const unsigned char*>(a_data);
		for (size_t i = 0; i < a_size; ++i) {
			high = (high ^ bytes[i]) * kPrime;
			low = (low ^ static_cast<unsigned char>(bytes[i] + 0x9d)) * kPrime;
		}
		// Final avalanche so short inputs still spread over both words.
		high ^= high >> 33;
		high *= 0xff51afd7ed558ccdull;
		high ^= high >> 33;
		low ^= low >> 29;
		low *= 0xc4ceb9fe1a85ec53ull;
		low ^= low >> 32;
		return { high, low };
	}

	/** @brief Hashes the characters of a string. */
	inline Hash128 HashString(std::string_view a_text)
	{
		return HashBytes(a_text.data(), a_text.size());
	}

	/** @brief Order-sensitive combination of two hashes. */
	inline Hash128 CombineHashes(const Hash128& a_first, const Hash128& a_second)
	{
		const std::array<uint64_t, 4> buffer{ a_first.high, a_first.low, a_second.high, a_second.low };
		return HashBytes(buffer.data(), buffer.size() * sizeof(uint64_t));
	}
}
