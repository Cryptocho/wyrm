#include <wyrm/render3d/animation.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace wyrm::render3d {
namespace {

bool finite(const glm::vec4& value) {
  return std::isfinite(value.x) && std::isfinite(value.y) &&
         std::isfinite(value.z) && std::isfinite(value.w);
}

glm::quat normalizedOrIdentity(const glm::quat& value) {
  const float lengthSquared = glm::dot(value, value);
  if (!std::isfinite(lengthSquared) || lengthSquared <= 1.0e-12f) {
    return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
  }
  return value * glm::inversesqrt(lengthSquared);
}

glm::quat quatFromGltf(const glm::vec4& value) {
  return normalizedOrIdentity(glm::quat{value.w, value.x, value.y, value.z});
}

glm::vec4 gltfFromQuat(const glm::quat& value) {
  const glm::quat rotation = normalizedOrIdentity(value);
  return {rotation.x, rotation.y, rotation.z, rotation.w};
}

glm::quat shortestSlerp(glm::quat from, glm::quat to, float amount) {
  from = normalizedOrIdentity(from);
  to = normalizedOrIdentity(to);
  // GLM's quaternion slerp flips the destination when dot(from, to) < 0.
  return normalizedOrIdentity(glm::slerp(from, to, amount));
}

float effectiveDuration(const AnimationClip& clip) {
  if (!std::isfinite(clip.duration) || clip.duration < 0.0f) {
    throw std::invalid_argument("animation duration must be finite and non-negative");
  }
  float duration = clip.duration;
  for (const AnimationChannel& channel : clip.channels) {
    if (!channel.keys.empty()) {
      const float lastTime = channel.keys.back().time;
      if (!std::isfinite(lastTime) || lastTime < 0.0f) {
        throw std::invalid_argument("animation key time must be finite and non-negative");
      }
      duration = std::max(duration, lastTime);
    }
  }
  return duration;
}

void validateChannelHeader(const Skeleton& skeleton,
                           const AnimationChannel& channel) {
  if (channel.node >= skeleton.nodes.size()) {
    throw std::out_of_range("animation channel node is outside the skeleton");
  }
  if (channel.path != AnimationPath::Translation &&
      channel.path != AnimationPath::Rotation &&
      channel.path != AnimationPath::Scale) {
    throw std::invalid_argument("animation channel has an unknown TRS path");
  }
  if (channel.interpolation != AnimationInterpolation::Step &&
      channel.interpolation != AnimationInterpolation::Linear &&
      channel.interpolation != AnimationInterpolation::CubicSpline) {
    throw std::invalid_argument("animation channel has an unknown interpolation mode");
  }
}

void validateSampleKey(const AnimationKey& key, bool cubic) {
  if (!std::isfinite(key.time) || key.time < 0.0f || !finite(key.value) ||
      (cubic && (!finite(key.inTangent) || !finite(key.outTangent)))) {
    throw std::invalid_argument("sampled animation key values and times must be finite");
  }
}

void validateAdjacentKeys(const AnimationKey& from, const AnimationKey& to,
                          bool cubic) {
  validateSampleKey(from, cubic);
  validateSampleKey(to, cubic);
  if (to.time <= from.time) {
    throw std::invalid_argument("sampled animation keys must have increasing times");
  }
}

float sampleTime(const AnimationClip& clip, float playPosition, bool loop) {
  if (!std::isfinite(playPosition)) {
    throw std::invalid_argument("animation play position must be finite");
  }
  const float duration = effectiveDuration(clip);
  if (!loop || duration <= 0.0f) {
    return std::max(playPosition, 0.0f);
  }
  float wrapped = std::fmod(playPosition, duration);
  if (wrapped < 0.0f) {
    wrapped += duration;
  }
  return wrapped;
}

glm::vec4 cubicValue(const AnimationKey& from, const AnimationKey& to,
                     float amount) {
  const float amountSquared = amount * amount;
  const float amountCubed = amountSquared * amount;
  const float duration = to.time - from.time;
  return (2.0f * amountCubed - 3.0f * amountSquared + 1.0f) * from.value +
         (amountCubed - 2.0f * amountSquared + amount) * duration * from.outTangent +
         (-2.0f * amountCubed + 3.0f * amountSquared) * to.value +
         (amountCubed - amountSquared) * duration * to.inTangent;
}

glm::vec4 sampleChannel(const AnimationChannel& channel, float time) {
  const std::vector<AnimationKey>& keys = channel.keys;
  if (keys.size() == 1 || time <= keys.front().time) {
    validateSampleKey(keys.front(), false);
    return keys.front().value;
  }
  if (time >= keys.back().time) {
    validateSampleKey(keys.back(), false);
    return keys.back().value;
  }

  const auto right = std::upper_bound(
      keys.begin(), keys.end(), time,
      [](float sample, const AnimationKey& key) { return sample < key.time; });
  const AnimationKey& to = *right;
  const AnimationKey& from = *(right - 1);
  const bool cubic = channel.interpolation == AnimationInterpolation::CubicSpline;
  validateAdjacentKeys(from, to, cubic);
  if (channel.interpolation == AnimationInterpolation::Step) {
    return from.value;
  }
  const float amount = (time - from.time) / (to.time - from.time);
  if (channel.interpolation == AnimationInterpolation::CubicSpline) {
    return cubicValue(from, to, amount);
  }
  if (channel.path == AnimationPath::Rotation) {
    return gltfFromQuat(shortestSlerp(quatFromGltf(from.value), quatFromGltf(to.value), amount));
  }
  return glm::mix(from.value, to.value, amount);
}

std::vector<core::Transform> sampleLocalTransforms(
    const Skeleton& skeleton, const AnimationClip& clip, float time) {
  std::vector<core::Transform> localTransforms;
  localTransforms.reserve(skeleton.nodes.size());
  for (const SkeletonNode& node : skeleton.nodes) {
    core::Transform rest = node.rest;
    rest.rotation = normalizedOrIdentity(rest.rotation);
    localTransforms.push_back(rest);
  }
  for (const AnimationChannel& channel : clip.channels) {
    validateChannelHeader(skeleton, channel);
    if (channel.keys.empty()) {
      continue;
    }
    const glm::vec4 value = sampleChannel(channel, time);
    core::Transform& node = localTransforms[channel.node];
    switch (channel.path) {
      case AnimationPath::Translation:
        node.position = {value.x, value.y, value.z};
        break;
      case AnimationPath::Rotation:
        node.rotation = quatFromGltf(value);
        break;
      case AnimationPath::Scale:
        node.scale = {value.x, value.y, value.z};
        break;
    }
  }
  return localTransforms;
}

void propagateWorldMatrices(const Skeleton& skeleton, SkeletonPose& pose) {
  const std::size_t count = skeleton.nodes.size();
  pose.nodeWorldMatrices.resize(count);
  std::vector<std::uint8_t> state(count, 0U);
  const auto visit = [&](const auto& self, std::size_t index) -> void {
    if (state[index] == 2U) {
      return;
    }
    if (state[index] == 1U) {
      throw std::invalid_argument("skeleton node hierarchy contains a cycle");
    }
    state[index] = 1U;
    const SkeletonNode& node = skeleton.nodes[index];
    const glm::mat4 local = pose.localTransforms[index].toMatrix();
    if (node.parent < -1 || (node.parent >= 0 &&
        static_cast<std::size_t>(node.parent) >= count)) {
      throw std::out_of_range("skeleton parent index is outside the hierarchy");
    }
    if (node.parent >= 0) {
      const std::size_t parent = static_cast<std::size_t>(node.parent);
      self(self, parent);
      pose.nodeWorldMatrices[index] = pose.nodeWorldMatrices[parent] * local;
    } else {
      pose.nodeWorldMatrices[index] = local;
    }
    state[index] = 2U;
  };
  for (std::size_t index = 0; index < count; ++index) {
    visit(visit, index);
  }
}

void validatePose(const Skeleton& skeleton, const SkeletonPose& pose) {
  if (pose.localTransforms.size() != skeleton.nodes.size() ||
      pose.nodeWorldMatrices.size() != skeleton.nodes.size()) {
    throw std::invalid_argument("skeleton pose does not match the hierarchy");
  }
}

}  // namespace

SkeletonPose sampleAnimation(const Skeleton& skeleton, const AnimationClip& clip,
                             float playPosition, bool loop) {
  SkeletonPose pose;
  pose.localTransforms =
      sampleLocalTransforms(skeleton, clip, sampleTime(clip, playPosition, loop));
  propagateWorldMatrices(skeleton, pose);
  return pose;
}

SkeletonPose crossFadeAnimations(const Skeleton& skeleton,
                                 const AnimationClip& from, float fromPosition,
                                 const AnimationClip& to, float toPosition,
                                 float blend, bool fromLoop, bool toLoop) {
  if (!std::isfinite(blend)) {
    throw std::invalid_argument("animation blend must be finite");
  }
  const float amount = std::clamp(blend, 0.0f, 1.0f);
  if (amount <= 0.0f) {
    return sampleAnimation(skeleton, from, fromPosition, fromLoop);
  }
  if (amount >= 1.0f) {
    return sampleAnimation(skeleton, to, toPosition, toLoop);
  }

  SkeletonPose resultPose;
  resultPose.localTransforms = sampleLocalTransforms(
      skeleton, from, sampleTime(from, fromPosition, fromLoop));
  const std::vector<core::Transform> targetTransforms = sampleLocalTransforms(
      skeleton, to, sampleTime(to, toPosition, toLoop));
  for (std::size_t index = 0; index < resultPose.localTransforms.size(); ++index) {
    core::Transform& result = resultPose.localTransforms[index];
    const core::Transform& target = targetTransforms[index];
    result.position = glm::mix(result.position, target.position, amount);
    result.rotation = shortestSlerp(result.rotation, target.rotation, amount);
    result.scale = glm::mix(result.scale, target.scale, amount);
  }
  propagateWorldMatrices(skeleton, resultPose);
  return resultPose;
}

glm::mat4 meshWorldMatrix(const SkeletonPose& pose, std::uint32_t meshNode,
                          const glm::mat4& actorWorld) {
  if (meshNode >= pose.nodeWorldMatrices.size()) {
    throw std::out_of_range("mesh node is outside the sampled pose");
  }
  return actorWorld * pose.nodeWorldMatrices[meshNode];
}

std::vector<glm::mat4> jointPalette(const Skeleton& skeleton,
                                    const SkeletonPose& pose,
                                    std::uint32_t skinIndex,
                                    std::uint32_t meshNode) {
  validatePose(skeleton, pose);
  if (skinIndex >= skeleton.skins.size()) {
    throw std::out_of_range("skin index is outside the skeleton");
  }
  if (meshNode >= skeleton.nodes.size()) {
    throw std::out_of_range("mesh node is outside the skeleton");
  }
  const Skin& skin = skeleton.skins[skinIndex];
  if (!skin.inverseBindMatrices.empty() &&
      skin.inverseBindMatrices.size() != skin.joints.size()) {
    throw std::invalid_argument("skin inverse bind count must match its joint count");
  }
  const glm::mat4& meshWorld = pose.nodeWorldMatrices[meshNode];
  const float determinant = glm::determinant(meshWorld);
  if (!std::isfinite(determinant) ||
      std::abs(determinant) <= std::numeric_limits<float>::epsilon()) {
    throw std::invalid_argument("skinned mesh node has a singular world transform");
  }
  const glm::mat4 inverseMeshWorld = glm::inverse(meshWorld);
  std::vector<glm::mat4> palette;
  palette.reserve(skin.joints.size());
  for (std::size_t index = 0; index < skin.joints.size(); ++index) {
    const std::uint32_t joint = skin.joints[index];
    if (joint >= pose.nodeWorldMatrices.size()) {
      throw std::out_of_range("skin joint node is outside the sampled pose");
    }
    const glm::mat4 inverseBind = skin.inverseBindMatrices.empty()
                                      ? glm::mat4{1.0f}
                                      : skin.inverseBindMatrices[index];
    palette.push_back(inverseMeshWorld * pose.nodeWorldMatrices[joint] * inverseBind);
  }
  return palette;
}

}  // namespace wyrm::render3d
