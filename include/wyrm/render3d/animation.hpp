#pragma once

#include <wyrm/core/transform.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace wyrm::render3d {

struct SkeletonNode final {
  core::Transform rest;
  std::int32_t parent = -1;
};

struct Skin final {
  std::vector<std::uint32_t> joints;
  // Empty means glTF's default identity inverse bind matrices.
  std::vector<glm::mat4> inverseBindMatrices;
};

struct Skeleton final {
  std::vector<SkeletonNode> nodes;
  std::vector<Skin> skins;
};

enum class AnimationPath : std::uint8_t { Translation, Rotation, Scale };
enum class AnimationInterpolation : std::uint8_t { Step, Linear, CubicSpline };

struct AnimationKey final {
  float time = 0.0f;
  // Translation/scale use xyz; rotation uses glTF xyzw order.
  glm::vec4 value{0.0f};
  // Cubic-spline derivatives in the same component order as value.
  glm::vec4 inTangent{0.0f};
  glm::vec4 outTangent{0.0f};
};

struct AnimationChannel final {
  std::uint32_t node = 0;
  AnimationPath path = AnimationPath::Translation;
  AnimationInterpolation interpolation = AnimationInterpolation::Linear;
  // Key times must be strictly increasing; importers should validate the full curve.
  std::vector<AnimationKey> keys;
};

struct AnimationClip final {
  std::string name;
  float duration = 0.0f;
  std::vector<AnimationChannel> channels;
};

struct SkeletonPose final {
  std::vector<core::Transform> localTransforms;
  // Actor-local matrices, in the same node order as Skeleton::nodes.
  std::vector<glm::mat4> nodeWorldMatrices;
};

// Time is in seconds. Non-looping clips clamp; looping clips wrap by duration.
// Channels omitted by a clip retain that node's rest property. Cubic keys store
// one value and its incoming/outgoing tangents (not glTF's packed triplets).
SkeletonPose sampleAnimation(const Skeleton& skeleton, const AnimationClip& clip,
                             float playPosition, bool loop = false);

// Samples both clips independently, then blends their local TRS values and
// propagates the resulting hierarchy. blend is clamped to [0, 1].
SkeletonPose crossFadeAnimations(const Skeleton& skeleton,
                                 const AnimationClip& from, float fromPosition,
                                 const AnimationClip& to, float toPosition,
                                 float blend, bool fromLoop = false,
                                 bool toLoop = false);

// World transform for a drawable node; keep actorWorld separate from the
// actor-local joint palette so palettes can be shared by all actor draws.
glm::mat4 meshWorldMatrix(const SkeletonPose& pose, std::uint32_t meshNode,
                          const glm::mat4& actorWorld = glm::mat4{1.0f});

// Palette entry i is inverse(meshNodeWorld) * jointWorld * inverseBind[i].
// The returned matrices are mesh-local, as expected by GPU skinning.
std::vector<glm::mat4> jointPalette(const Skeleton& skeleton,
                                    const SkeletonPose& pose,
                                    std::uint32_t skinIndex,
                                    std::uint32_t meshNode);

}  // namespace wyrm::render3d
