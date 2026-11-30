#include "Features/Wind.h"

#include "Globals.h"
#include "State.h"

#include <algorithm>
#include <cmath>

namespace
{
	bool IsFiniteSource(const WindField::TransientWindSource& a_source)
	{
		return std::isfinite(a_source.origin.x) && std::isfinite(a_source.origin.y) &&
		       std::isfinite(a_source.origin.z) && std::isfinite(a_source.direction.x) &&
		       std::isfinite(a_source.direction.y) && std::isfinite(a_source.direction.z) &&
		       std::isfinite(a_source.wavefrontDistance) && std::isfinite(a_source.strength) &&
		       std::isfinite(a_source.maxDistance) && std::isfinite(a_source.waveHalfWidth) &&
		       std::isfinite(a_source.propagationSpeed) && std::isfinite(a_source.coneSpreadTangent) &&
		       std::isfinite(a_source.decayTime) && std::isfinite(a_source.collisionRadius) &&
		       std::isfinite(a_source.sideSpreadTangent) && std::isfinite(a_source.sideStrength) &&
		       std::isfinite(a_source.verticalScale) && std::isfinite(a_source.falloffWidth);
	}

	float EvaluateWindResponse(float a_speed, const std::array<float, 3>& a_response)
	{
		using WindSettingsLimits::kWindResponseSpeeds;
		const float speed = std::max(a_speed, 0.0f);
		if (speed <= kWindResponseSpeeds[0])
			return std::lerp(0.0f, a_response[0], speed / kWindResponseSpeeds[0]);
		if (speed <= kWindResponseSpeeds[1])
			return std::lerp(a_response[0], a_response[1],
				(speed - kWindResponseSpeeds[0]) / (kWindResponseSpeeds[1] - kWindResponseSpeeds[0]));
		if (speed <= kWindResponseSpeeds[2])
			return std::lerp(a_response[1], a_response[2],
				(speed - kWindResponseSpeeds[1]) / (kWindResponseSpeeds[2] - kWindResponseSpeeds[1]));
		return a_response[2] * speed;
	}
}

void Wind::UpdateWeatherWind()
{
	ambientWindVelocity = float3{};
	const auto* sky = globals::game::sky;
	const float activeWindIntensity = sky && std::isfinite(sky->windSpeed) ? std::clamp(sky->windSpeed, 0.0f, 1.0f) : 0.0f;
	// Sky::windAngle is counter-clockwise from +X, the convention Tree Wind and the rain use.
	if (sky && std::isfinite(sky->windAngle))
		ambientWindVelocity = float3{ std::cos(sky->windAngle) * activeWindIntensity, std::sin(sky->windAngle) * activeWindIntensity, 0.0f };
}

void Wind::UpdateWindField(const float3& a_direction, float a_speed, float a_frameTime)
{
	const float gustAdvectionSpeed = EvaluateWindResponse(a_speed, settings.windFieldGustAdvectionResponse) *
	                                 windFieldTuning.gustAdvectionBaseSpeed *
	                                 windFieldTuning.gustAdvectionMultiplier;
	windFieldAdvectionSpeed = std::isfinite(gustAdvectionSpeed) ? std::max(gustAdvectionSpeed, 0.0f) : 0.0f;
	windFieldTravelDelta = std::isfinite(a_frameTime) ? windFieldAdvectionSpeed * std::max(a_frameTime, 0.0f) : 0.0f;
	if (!windFieldHasPreviousSample) {
		windFieldCurrent = WindField::CreateField(a_direction, a_speed);
		windFieldTransition = windFieldCurrent;
		windFieldTransitionBlend = 1.0f;
		windFieldHasPreviousSample = true;
	} else {
		// A direction change starts a new fixed-orientation field and blends the old one into it.
		constexpr float kOneDegreeDirectionChangeCosine = 0.9998477f;
		const float directionDot = windFieldCurrent.direction.x * a_direction.x +
		                           windFieldCurrent.direction.y * a_direction.y;
		if (!windFieldTransitionActive && directionDot < kOneDegreeDirectionChangeCosine) {
			windFieldTransition = windFieldCurrent;
			windFieldCurrent = WindField::CreateField(a_direction, a_speed);
			windFieldTransitionElapsed = 0.0f;
			windFieldTransitionBlend = 0.0f;
			windFieldTransitionActive = true;
		}
	}
	WindField::SetFieldSpeed(windFieldCurrent, a_speed);
	WindField::AdvanceField(windFieldCurrent, windFieldTravelDelta);
	if (windFieldTransitionActive) {
		WindField::SetFieldSpeed(windFieldTransition, a_speed);
		WindField::AdvanceField(windFieldTransition, windFieldTravelDelta);
		windFieldTransitionElapsed += a_frameTime;
		const float transitionDuration = std::clamp(settings.windFieldDirectionTransitionDuration, 0.0f, 30.0f);
		windFieldTransitionBlend = transitionDuration > 0.0f ?
		                               std::clamp(windFieldTransitionElapsed / transitionDuration, 0.0f, 1.0f) :
		                               1.0f;
		if (windFieldTransitionBlend >= 1.0f)
			windFieldTransitionActive = false;
	} else {
		windFieldTransitionBlend = 1.0f;
	}
}

WindFieldGPUData Wind::GetFieldGPUData() const
{
	WindFieldGPUData data{};
	data.tuning = windFieldTuning;
	data.current = windFieldCurrent;
	data.transition = windFieldTransition;
	data.transitionData = float4{ windFieldTransitionBlend, 0.0f, windFieldAdvectionSpeed, globals::state->timer };
	const std::lock_guard lock(transientWindImpulseMutex);
	data.activeCounts = { activeTransientWindImpulseCount, 0u, 0u, 0u };
	data.transients = transientWindImpulses;
	return data;
}

void Wind::UploadFieldData()
{
	const uint32_t frame = globals::state->frameCount;
	if (fieldUploadFrame == frame || !grassState.fieldConstantBuffer)
		return;
	fieldUploadFrame = frame;
	grassState.fieldConstantBuffer->Update(GetFieldGPUData());
}

float2 Wind::GetBlendedAmbientWind() const
{
	const float3 transitionVelocity = windFieldTransition.direction * windFieldTransition.speed;
	const float3 currentVelocity = windFieldCurrent.direction * windFieldCurrent.speed;
	const float3 velocity = transitionVelocity + (currentVelocity - transitionVelocity) * windFieldTransitionBlend;
	return { velocity.x, velocity.y };
}

WindField::WindSample Wind::SampleWind(const float3& a_worldPosition) const noexcept
{
	auto sample = WindField::SampleField(a_worldPosition, windFieldCurrent, windFieldTuning);
	if (windFieldTransitionBlend < 1.0f) {
		const auto previousSample = WindField::SampleField(a_worldPosition, windFieldTransition, windFieldTuning);
		sample.velocity = previousSample.velocity + (sample.velocity - previousSample.velocity) * windFieldTransitionBlend;
		sample.ambientGust = previousSample.ambientGust + (sample.ambientGust - previousSample.ambientGust) * windFieldTransitionBlend;
	}
	const std::lock_guard lock(transientWindImpulseMutex);
	const auto transientSample = WindField::SampleTransientImpulses(a_worldPosition,
		std::span{ transientWindImpulses }.first(activeTransientWindImpulseCount));
	sample.velocity += transientSample.velocity;
	sample.transientImpulse = std::max(sample.transientImpulse, transientSample.intensity);
	return sample;
}

void Wind::PublishWindState() noexcept
{
	std::scoped_lock lock(transientWindImpulseMutex, publishedWindMutex);
	publishedWindState.tuning = windFieldTuning;
	publishedWindState.current = windFieldCurrent;
	publishedWindState.transition = windFieldTransition;
	publishedWindState.transitionBlend = windFieldTransitionBlend;
	publishedWindState.transientCount = activeTransientWindImpulseCount;
	std::copy_n(transientWindImpulses.begin(), activeTransientWindImpulseCount, publishedWindState.transients.begin());
	std::copy_n(transientWindImpulsePhysics.begin(), activeTransientWindImpulseCount, publishedWindState.transientPhysics.begin());
	++publishedWindState.frameId;
	publishedWindState.valid = windFieldHasPreviousSample;
}

bool Wind::GetPublishedAmbientWind(float2& o_direction, float& o_speed) const noexcept
{
	PublishedWindState state;
	{
		std::shared_lock lock(publishedWindMutex);
		if (!publishedWindState.valid)
			return false;
		state = publishedWindState;
	}
	const float3 transitionVelocity = state.transition.direction * state.transition.speed;
	const float3 currentVelocity = state.current.direction * state.current.speed;
	const float3 baseVelocity = transitionVelocity + (currentVelocity - transitionVelocity) * state.transitionBlend;
	const float speed = std::hypot(baseVelocity.x, baseVelocity.y);
	o_speed = speed;
	o_direction = speed > 1e-6f ? float2{ baseVelocity.x / speed, baseVelocity.y / speed } :
	                              float2{ state.current.direction.x, state.current.direction.y };
	return true;
}

bool Wind::SamplePublishedWind(std::span<const float3> a_worldPositions,
	std::span<PublishedWindSample> a_samples) const noexcept
{
	if (a_worldPositions.size() != a_samples.size())
		return false;

	PublishedWindState state;
	{
		std::shared_lock lock(publishedWindMutex);
		if (!publishedWindState.valid)
			return false;
		state = publishedWindState;
	}
	const float3 transitionVelocity = state.transition.direction * state.transition.speed;
	const float3 currentVelocity = state.current.direction * state.current.speed;
	const float3 baseVelocity = transitionVelocity + (currentVelocity - transitionVelocity) * state.transitionBlend;
	for (std::size_t index = 0; index < a_worldPositions.size(); ++index) {
		auto ambientSample = WindField::SampleField(a_worldPositions[index], state.current, state.tuning);
		if (state.transitionBlend < 1.0f) {
			const auto transitionSample = WindField::SampleField(a_worldPositions[index], state.transition, state.tuning);
			ambientSample.velocity = transitionSample.velocity + (ambientSample.velocity - transitionSample.velocity) * state.transitionBlend;
			ambientSample.ambientGust = transitionSample.ambientGust + (ambientSample.ambientGust - transitionSample.ambientGust) * state.transitionBlend;
		}
		WindField::TransientImpulseSample transientSample{};
		float3 windExcludingHavokImpulses = ambientSample.velocity;
		for (uint32_t sourceIndex = 0; sourceIndex < state.transientCount; ++sourceIndex) {
			const auto sourceSample = WindField::SampleTransientImpulse(a_worldPositions[index], state.transients[sourceIndex]);
			transientSample.velocity += sourceSample.velocity;
			transientSample.intensity = std::max(transientSample.intensity, sourceSample.intensity);
			if (state.transientPhysics[sourceIndex] == TransientWindPhysics::Wind)
				windExcludingHavokImpulses += sourceSample.velocity;
		}
		a_samples[index] = {
			baseVelocity,
			ambientSample.velocity - baseVelocity,
			transientSample.velocity,
			ambientSample.velocity + transientSample.velocity,
			windExcludingHavokImpulses,
			ambientSample.ambientGust,
			transientSample.intensity,
			state.frameId
		};
	}
	return true;
}

void Wind::QueueTransientWindSource(const WindField::TransientWindSource& a_source,
	TransientWindSourceOwner a_owner, TransientWindSourcePriority a_priority,
	TransientWindPhysics a_physics)
{
	std::lock_guard lock(transientWindImpulseMutex);
	pendingTransientWindSources.push_back({ a_source, a_owner, a_priority, ++transientWindSourceSequence, a_physics });
	if (pendingTransientWindSources.size() > WindField::kTransientImpulseCapacity) {
		const auto leastImportant = std::ranges::min_element(
			pendingTransientWindSources, [](const auto& left, const auto& right) {
				if (left.priority != right.priority)
					return left.priority < right.priority;
				return left.sequence < right.sequence;
			});
		pendingTransientWindSources.erase(leastImportant);
	}
}

void Wind::ClearTransientWindSources(TransientWindSourceOwner a_owner)
{
	std::lock_guard lock(transientWindImpulseMutex);
	const auto isOwned = [a_owner](const auto& source) { return source.owner == a_owner; };
	std::erase_if(activeTransientWindSources, isOwned);
	std::erase_if(pendingTransientWindSources, isOwned);

	uint32_t outputIndex = 0;
	for (uint32_t index = 0; index < activeTransientWindImpulseCount; ++index) {
		if (transientWindImpulseOwners[index] == a_owner)
			continue;
		transientWindImpulses[outputIndex] = transientWindImpulses[index];
		transientWindImpulseOwners[outputIndex] = transientWindImpulseOwners[index];
		transientWindImpulsePhysics[outputIndex] = transientWindImpulsePhysics[index];
		++outputIndex;
	}
	for (uint32_t index = outputIndex; index < activeTransientWindImpulseCount; ++index) {
		transientWindImpulses[index] = {};
		transientWindImpulseOwners[index] = {};
		transientWindImpulsePhysics[index] = {};
	}
	activeTransientWindImpulseCount = outputIndex;
}

void Wind::ClearTransientWindImpulses()
{
	std::lock_guard lock(transientWindImpulseMutex);
	transientWindImpulses = {};
	transientWindImpulseOwners = {};
	transientWindImpulsePhysics = {};
	activeTransientWindImpulseCount = 0;
	activeTransientWindSources.clear();
	pendingTransientWindSources.clear();
}

void Wind::UpdateTransientWindImpulses(float a_frameTime)
{
	std::lock_guard lock(transientWindImpulseMutex);

	// Fronts travel at their propagation speed and are dropped once they and their trailing falloff pass maxDistance.
	const float frameTime = std::isfinite(a_frameTime) ? std::max(a_frameTime, 0.0f) : 0.0f;
	for (std::size_t index = 0; index < activeTransientWindSources.size();) {
		auto& impulse = activeTransientWindSources[index].source;
		const float travelDelta = std::isfinite(impulse.propagationSpeed) ? std::max(impulse.propagationSpeed, 0.0f) * frameTime : 0.0f;
		impulse.wavefrontDistance += travelDelta;
		const float decayTime = std::clamp(std::isfinite(impulse.decayTime) ? impulse.decayTime : 0.0f, 0.0f,
			WindField::kTransientImpulseMaximumDecayTime);
		const float retentionDistance = impulse.maxDistance + std::abs(impulse.waveHalfWidth) +
		                                std::max(impulse.propagationSpeed, 0.0f) * decayTime;
		if (!std::isfinite(impulse.wavefrontDistance) || impulse.wavefrontDistance >= retentionDistance)
			activeTransientWindSources.erase(activeTransientWindSources.begin() + index);
		else
			++index;
	}

	for (auto& pendingSource : pendingTransientWindSources) {
		pendingSource.source.wavefrontDistance = 0.0f;
		activeTransientWindSources.push_back(pendingSource);
	}
	pendingTransientWindSources.clear();
	std::erase_if(activeTransientWindSources, [](const auto& a_managed) { return !IsFiniteSource(a_managed.source); });
	std::ranges::stable_sort(activeTransientWindSources, [](const auto& left, const auto& right) {
		if (left.priority != right.priority)
			return left.priority > right.priority;
		return left.sequence > right.sequence;
	});
	if (activeTransientWindSources.size() > WindField::kTransientImpulseCapacity)
		activeTransientWindSources.resize(WindField::kTransientImpulseCapacity);

	transientWindImpulses = {};
	transientWindImpulseOwners = {};
	transientWindImpulsePhysics = {};
	activeTransientWindImpulseCount = static_cast<uint32_t>(activeTransientWindSources.size());
	for (uint32_t index = 0; index < activeTransientWindImpulseCount; ++index) {
		transientWindImpulses[index] = activeTransientWindSources[index].source;
		transientWindImpulseOwners[index] = activeTransientWindSources[index].owner;
		transientWindImpulsePhysics[index] = activeTransientWindSources[index].physics;
	}
}
