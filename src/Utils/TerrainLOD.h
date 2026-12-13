#pragma once

// Distant terrain globals and geometry fields that this fork's CommonLib does not declare.
// Addresses and offsets mirror Open Shaders' CommonLib (645723cf22c207e648db86b7170429eada48bad6):
// BGSTerrainManager.cpp, BGSDistantTreeBlock.cpp, NiAVObject::GetLODMode and BSMeshLODTriShape.

namespace Util::TerrainLOD
{
	/** @brief The terrain manager of the loaded worldspace, or null indoors and before load. */
	inline RE::BGSTerrainManager* GetActiveManager()
	{
		static REL::Relocation<RE::BGSTerrainManager**> manager{ REL::RelocationID(516111, 402262) };
		return *manager;
	}

	/** @brief Lock the engine holds while it attaches or detaches distant terrain nodes. */
	inline RE::BSSpinLock& GetCameraTerrainLock()
	{
		static REL::Relocation<RE::BSSpinLock*> lock{ REL::RelocationID(516179, 402330) };
		return *lock;
	}

	/** @brief Root of the distant terrain (LOD land) meshes. */
	inline RE::NiPointer<RE::NiNode>& GetLODLandRoot()
	{
		static REL::Relocation<RE::NiPointer<RE::NiNode>*> root{ REL::RelocationID(516173, 402324) };
		return *root;
	}

	/** @brief Root of the distant object (object LOD) meshes. */
	inline RE::NiPointer<RE::NiNode>& GetLODObjectRoot()
	{
		static REL::Relocation<RE::NiPointer<RE::NiNode>*> root{ REL::RelocationID(516174, 402325) };
		return *root;
	}

	/** @brief Root of the distant tree billboards. */
	inline RE::NiPointer<RE::NiNode>& GetTreeNode()
	{
		static REL::Relocation<RE::NiPointer<RE::NiNode>*> root{ REL::RelocationID(516170, 402321) };
		return *root;
	}

	/** @brief True while a loading screen is up and terrain is being rebuilt. */
	inline bool LoadScreenUp()
	{
		static REL::Relocation<bool*> up{ REL::RelocationID(516108, 402259) };
		return *up;
	}

	/** @brief Shared texture atlas the distant tree billboards sample. */
	inline RE::NiPointer<RE::NiTexture>& GetTreeAtlasTexture()
	{
		static REL::Relocation<RE::NiPointer<RE::NiTexture>*> texture{ REL::RelocationID(516086, 402199) };
		return *texture;
	}

	/** @brief BGSTerrainManager's first byte is its world-map mode flag (CommonLib calls it unk00). */
	inline bool IsMapMode(const RE::BGSTerrainManager* a_manager)
	{
		return a_manager && *reinterpret_cast<const bool*>(a_manager);
	}

	/** @brief NiAVObject's LOD level byte at 0x108: level index, 0x80 set when only that level draws. */
	inline std::uint8_t GetLODMode(const RE::NiAVObject* a_object)
	{
		return *reinterpret_cast<const std::uint8_t*>(reinterpret_cast<std::uintptr_t>(a_object) + 0x108);
	}

	/** @brief BSMeshLODTriShape's triangle count per LOD level, stored at 0x160. */
	inline const std::array<std::uint32_t, 3>& GetMeshLODTriangleCounts(const RE::BSGeometry* a_geometry)
	{
		return *reinterpret_cast<const std::array<std::uint32_t, 3>*>(reinterpret_cast<std::uintptr_t>(a_geometry) + 0x160);
	}
}
