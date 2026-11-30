#include "WindTreeBounds.h"

#include "RE/B/BSBound.h"
#include "RE/B/BSLeafAnimNode.h"
#include "RE/N/NiFloatsExtraData.h"
#include "RE/T/TESProcessor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// Ported from Open Shaders' TreeWindPatcher (bounds only; the per-tree JSON rules are not part of this port).
namespace
{
	const RE::BSFixedString& BoundsName()
	{
		static const RE::BSFixedString name = "OS_TreeWindBounds";
		return name;
	}

	constexpr std::size_t kBoundsValueCount = 8;
	constexpr float kMinimumBoundExtent = 1e-3f;

	struct ModelAabb
	{
		RE::NiPoint3 minimum{ std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
		RE::NiPoint3 maximum{ std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest() };
		bool valid = false;
	};

	bool IsTreeModel(const char* a_modelName)
	{
		std::string path(a_modelName);
		std::ranges::transform(path, path.begin(), [](char c) { return c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
		return path.find("trees/") != std::string::npos;
	}

	void IncludePoint(ModelAabb& a_bounds, const RE::NiPoint3& a_point)
	{
		if (!std::isfinite(a_point.x) || !std::isfinite(a_point.y) || !std::isfinite(a_point.z))
			return;
		a_bounds.minimum.x = std::min(a_bounds.minimum.x, a_point.x);
		a_bounds.minimum.y = std::min(a_bounds.minimum.y, a_point.y);
		a_bounds.minimum.z = std::min(a_bounds.minimum.z, a_point.z);
		a_bounds.maximum.x = std::max(a_bounds.maximum.x, a_point.x);
		a_bounds.maximum.y = std::max(a_bounds.maximum.y, a_point.y);
		a_bounds.maximum.z = std::max(a_bounds.maximum.z, a_point.z);
		a_bounds.valid = true;
	}

	void IncludeTransformedBox(ModelAabb& a_bounds, const RE::NiPoint3& a_center, const RE::NiPoint3& a_extents, const RE::NiTransform& a_transform)
	{
		for (int x = -1; x <= 1; x += 2)
			for (int y = -1; y <= 1; y += 2)
				for (int z = -1; z <= 1; z += 2)
					IncludePoint(a_bounds, a_transform * RE::NiPoint3{ a_center.x + a_extents.x * static_cast<float>(x), a_center.y + a_extents.y * static_cast<float>(y), a_center.z + a_extents.z * static_cast<float>(z) });
	}

	std::optional<RE::NiTransform> GetTransformToAncestor(const RE::NiAVObject* a_object, const RE::NiAVObject* a_ancestor)
	{
		RE::NiTransform transform;
		const auto* current = a_object;
		while (current && current != a_ancestor) {
			transform = current->local * transform;
			current = current->parent;
		}
		return current == a_ancestor ? std::optional{ transform } : std::nullopt;
	}

	const RE::BSBound* FindAuthoredBound(const RE::NiAVObject* a_object, const RE::NiAVObject*& o_owner)
	{
		static REL::Relocation<const RE::NiRTTI*> boundRTTI{ RE::BSBound::Ni_RTTI };
		for (const auto* current = a_object; current; current = current->parent) {
			for (std::uint16_t index = 0; index < current->GetExtraDataSize(); ++index) {
				const auto* extraData = current->GetExtraDataAt(index);
				if (extraData && extraData->GetRTTI() == boundRTTI.get()) {
					o_owner = current;
					return static_cast<const RE::BSBound*>(extraData);
				}
			}
		}
		return nullptr;
	}

	// No C++ objects with destructors in here: __try needs a plain frame.
	bool CopyVertexPositions(const std::uint8_t* a_vertexData, std::uint32_t a_vertexSize, std::uint32_t a_vertexCount, RE::NiPoint3* o_positions)
	{
		__try {
			for (std::uint32_t index = 0; index < a_vertexCount; ++index)
				std::memcpy(&o_positions[index], a_vertexData + static_cast<std::size_t>(a_vertexSize) * index, sizeof(RE::NiPoint3));
		} __except (1) {
			return false;
		}
		return true;
	}

	bool IncludeGeometryVertices(ModelAabb& a_bounds, RE::BSGeometry& a_geometry, const RE::NiTransform& a_geometryToLeaf)
	{
		auto* rendererData = a_geometry.GetGeometryRuntimeData().rendererData;
		auto* triShape = a_geometry.AsTriShape();
		if (!rendererData || !triShape || !rendererData->rawVertexData || !rendererData->vertexDesc.HasFlag(RE::BSGraphics::Vertex::Flags::VF_VERTEX))
			return false;
		const std::uint32_t vertexSize = rendererData->vertexDesc.GetSize();
		const std::uint32_t vertexCount = triShape->GetTrishapeRuntimeData().vertexCount;
		if (vertexSize < sizeof(RE::NiPoint3) || vertexCount == 0)
			return false;
		std::vector<RE::NiPoint3> positions(vertexCount);
		if (!CopyVertexPositions(rendererData->rawVertexData, vertexSize, vertexCount, positions.data()))
			return false;
		for (const auto& position : positions)
			IncludePoint(a_bounds, a_geometryToLeaf * position);
		return true;
	}

	ModelAabb CalculateTreeBounds(RE::BSLeafAnimNode& a_leafParent)
	{
		ModelAabb bounds;
		bool usedNonVertexFallback = false;
		RE::BSVisit::TraverseScenegraphObjects(&a_leafParent, [&](RE::NiAVObject* a_object) {
			if (auto* geometry = a_object->AsGeometry()) {
				const auto geometryToLeaf = GetTransformToAncestor(geometry, &a_leafParent);
				const auto& modelBound = geometry->GetModelData().modelBound;
				const bool hasVertexBounds = geometryToLeaf && IncludeGeometryVertices(bounds, *geometry, *geometryToLeaf);
				if (!hasVertexBounds)
					usedNonVertexFallback = true;
				if (geometryToLeaf && !hasVertexBounds && std::isfinite(modelBound.radius) && modelBound.radius > 0.0f) {
					const auto center = *geometryToLeaf * modelBound.center;
					const float radius = std::abs(geometryToLeaf->scale) * modelBound.radius;
					IncludeTransformedBox(bounds, center, { radius, radius, radius }, RE::NiTransform{});
				}
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		if (bounds.valid && !usedNonVertexFallback)
			return bounds;

		const RE::NiAVObject* boundOwner = nullptr;
		if (const auto* authoredBound = FindAuthoredBound(&a_leafParent, boundOwner)) {
			if (const auto leafToOwner = GetTransformToAncestor(&a_leafParent, boundOwner)) {
				ModelAabb authoredBounds;
				IncludeTransformedBox(authoredBounds, authoredBound->center, authoredBound->extents, leafToOwner->Invert());
				if (authoredBounds.valid)
					return authoredBounds;
			}
		}
		return bounds;
	}

	void SetTreeBoundsExtraData(RE::BSGeometry& a_geometry, const ModelAabb& a_leafBounds, const RE::NiTransform& a_geometryToLeaf)
	{
		ModelAabb geometryBounds;
		const auto leafToGeometry = a_geometryToLeaf.Invert();
		const RE::NiPoint3 center{ (a_leafBounds.minimum.x + a_leafBounds.maximum.x) * 0.5f, (a_leafBounds.minimum.y + a_leafBounds.maximum.y) * 0.5f, (a_leafBounds.minimum.z + a_leafBounds.maximum.z) * 0.5f };
		const RE::NiPoint3 extents{ (a_leafBounds.maximum.x - a_leafBounds.minimum.x) * 0.5f, (a_leafBounds.maximum.y - a_leafBounds.minimum.y) * 0.5f, (a_leafBounds.maximum.z - a_leafBounds.minimum.z) * 0.5f };
		IncludeTransformedBox(geometryBounds, center, extents, leafToGeometry);
		if (!geometryBounds.valid)
			return;
		const float height = geometryBounds.maximum.z - geometryBounds.minimum.z;
		if (height <= kMinimumBoundExtent)
			return;
		// The trunk axis runs up the leaf node's Z from its origin (clamped into the bounds) to the crown top.
		const float probeBaseHeight = std::clamp(0.0f, a_leafBounds.minimum.z, a_leafBounds.maximum.z);
		const RE::NiPoint3 probeBase = leafToGeometry * RE::NiPoint3{ 0.0f, 0.0f, probeBaseHeight };
		const RE::NiPoint3 probeTop = leafToGeometry * RE::NiPoint3{ 0.0f, 0.0f, a_leafBounds.maximum.z };
		if (!std::isfinite(probeBase.x) || !std::isfinite(probeBase.y) || !std::isfinite(probeBase.z) ||
			!std::isfinite(probeTop.x) || !std::isfinite(probeTop.y) || !std::isfinite(probeTop.z))
			return;

		const std::vector values{ geometryBounds.minimum.z, height, probeBase.x, probeBase.y, probeBase.z, probeTop.x, probeTop.y, probeTop.z };
		if (auto* existing = a_geometry.GetExtraData(BoundsName())) {
			static REL::Relocation<const RE::NiRTTI*> floatsRTTI{ RE::NiFloatsExtraData::Ni_RTTI };
			if (existing->GetRTTI() == floatsRTTI.get()) {
				auto* boundsData = static_cast<RE::NiFloatsExtraData*>(existing);
				if (boundsData->size == kBoundsValueCount && boundsData->value)
					std::ranges::copy(values, boundsData->value);
			}
			return;
		}
		if (auto* extraData = RE::NiFloatsExtraData::Create(BoundsName(), values))
			a_geometry.AddExtraData(extraData);
	}

	void ApplyModelData(const char* a_modelName, RE::NiNode* a_root)
	{
		if (!a_modelName || !a_root || !IsTreeModel(a_modelName))
			return;
		RE::BSVisit::TraverseScenegraphObjects(a_root, [&](RE::NiAVObject* a_object) {
			if (auto* leafParent = netimmerse_cast<RE::BSLeafAnimNode*>(a_object)) {
				const auto bounds = CalculateTreeBounds(*leafParent);
				if (bounds.valid) {
					RE::BSVisit::TraverseScenegraphObjects(leafParent, [&](RE::NiAVObject* a_child) {
						if (auto* geometry = a_child->AsGeometry()) {
							if (const auto geometryToLeaf = GetTransformToAncestor(geometry, leafParent))
								SetTreeBoundsExtraData(*geometry, bounds, *geometryToLeaf);
						}
						return RE::BSVisit::BSVisitControl::kContinue;
					});
				}
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
	}

	// Runs while the model is being created, before it is attached to the scene: walking it here is safe.
	struct TESProcessorPostCreate
	{
		static void thunk(RE::TESModelDB::TESProcessor* a_this, const RE::BSModelDB::DBTraits::ArgsType& a_args, const char* a_modelName, RE::NiPointer<RE::NiNode>& a_root, std::uint32_t& a_typeOut)
		{
			func(a_this, a_args, a_modelName, a_root, a_typeOut);
			ApplyModelData(a_modelName, a_root.get());
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

namespace WindTreeBounds
{
	void Install()
	{
		stl::write_vfunc<0x1, TESProcessorPostCreate>(RE::VTABLE_TESModelDB____TESProcessor[0]);
	}

	bool Read(const RE::BSGeometry& a_geometry, Bounds& o_bounds)
	{
		static REL::Relocation<const RE::NiRTTI*> floatsRTTI{ RE::NiFloatsExtraData::Ni_RTTI };
		const auto* data = a_geometry.GetExtraData(BoundsName());
		if (!data || data->GetRTTI() != floatsRTTI.get())
			return false;
		const auto* boundsData = static_cast<const RE::NiFloatsExtraData*>(data);
		if (boundsData->size != kBoundsValueCount || !boundsData->value)
			return false;
		const float height = boundsData->value[1];
		const float3 probeBase{ boundsData->value[2], boundsData->value[3], boundsData->value[4] };
		const float3 probeTop{ boundsData->value[5], boundsData->value[6], boundsData->value[7] };
		if (!std::isfinite(height) || height <= kMinimumBoundExtent ||
			!std::isfinite(probeBase.x) || !std::isfinite(probeBase.y) || !std::isfinite(probeBase.z) ||
			!std::isfinite(probeTop.x) || !std::isfinite(probeTop.y) || !std::isfinite(probeTop.z))
			return false;
		o_bounds = { probeBase, probeTop, height };
		return true;
	}
}
