#include <wyrm/render3d/animation.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

using namespace wyrm::render3d;

void expect(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

bool near(float lhs, float rhs, float epsilon = 1.0e-4f) {
  return std::abs(lhs - rhs) <= epsilon;
}

bool near(const glm::vec3& lhs, const glm::vec3& rhs, float epsilon = 1.0e-4f) {
  return near(lhs.x, rhs.x, epsilon) && near(lhs.y, rhs.y, epsilon) &&
         near(lhs.z, rhs.z, epsilon);
}

glm::vec4 gltfQuat(const glm::quat& rotation) {
  return {rotation.x, rotation.y, rotation.z, rotation.w};
}

AnimationKey key(float time, glm::vec4 value) {
  AnimationKey result;
  result.time = time;
  result.value = value;
  return result;
}

void testLinearStepAndRestDefaults() {
  Skeleton skeleton;
  skeleton.nodes.resize(2);
  skeleton.nodes[0].rest.position = {7.0f, 8.0f, 9.0f};
  skeleton.nodes[0].rest.scale = {2.0f, 3.0f, 4.0f};
  skeleton.nodes[1].rest.position = {-2.0f, 0.0f, 1.0f};

  AnimationClip linear;
  linear.name = "Walk";
  AnimationChannel move;
  move.node = 0;
  move.path = AnimationPath::Translation;
  move.keys = {key(1.0f, {3.0f, 0.0f, 0.0f, 0.0f}),
               key(3.0f, {7.0f, 2.0f, 0.0f, 0.0f})};
  linear.channels.push_back(move);

  expect(linear.name == "Walk", "animation clip name was not retained");
  expect(near(sampleAnimation(skeleton, linear, -4.0f).localTransforms[0].position,
              {3.0f, 0.0f, 0.0f}), "linear channel did not clamp before its first key");
  const SkeletonPose middle = sampleAnimation(skeleton, linear, 2.0f);
  expect(near(middle.localTransforms[0].position, {5.0f, 1.0f, 0.0f}),
         "linear translation was not interpolated between keys");
  expect(near(middle.localTransforms[0].scale, {2.0f, 3.0f, 4.0f}) &&
             near(middle.localTransforms[1].position, {-2.0f, 0.0f, 1.0f}),
         "unanimated TRS properties did not retain their rest defaults");
  expect(near(sampleAnimation(skeleton, linear, 20.0f).localTransforms[0].position,
              {7.0f, 2.0f, 0.0f}), "linear channel did not clamp after its last key");

  AnimationClip step;
  AnimationChannel stepped;
  stepped.node = 1;
  stepped.interpolation = AnimationInterpolation::Step;
  stepped.keys = {key(1.0f, {1.0f, 0.0f, 0.0f, 0.0f}),
                  key(3.0f, {3.0f, 0.0f, 0.0f, 0.0f})};
  step.channels.push_back(stepped);
  expect(near(sampleAnimation(skeleton, step, 1.0f).localTransforms[1].position.x, 1.0f) &&
             near(sampleAnimation(skeleton, step, 2.999f).localTransforms[1].position.x, 1.0f) &&
             near(sampleAnimation(skeleton, step, 3.0f).localTransforms[1].position.x, 3.0f),
         "STEP sampling did not switch exactly at the next key time");
  expect(near(sampleAnimation(skeleton, step, 3.0f, true).localTransforms[1].position.x, 1.0f) &&
             near(sampleAnimation(skeleton, step, -1.0f, true).localTransforms[1].position.x, 1.0f),
         "looping did not wrap exact-duration and negative positions");
}

void testQuaternionSlerpAndCubicTangents() {
  Skeleton skeleton;
  skeleton.nodes.resize(1);

  AnimationClip rotationClip;
  AnimationChannel rotation;
  rotation.path = AnimationPath::Rotation;
  const glm::quat identity{1.0f, 0.0f, 0.0f, 0.0f};
  const glm::quat turn = glm::angleAxis(glm::pi<float>() * (2.0f / 3.0f),
                                        glm::vec3{0.0f, 0.0f, 1.0f});
  rotation.keys = {key(0.0f, gltfQuat(identity)), key(2.0f, gltfQuat(turn))};
  rotationClip.channels.push_back(rotation);
  const glm::quat halfway = sampleAnimation(skeleton, rotationClip, 1.0f).localTransforms[0].rotation;
  const glm::quat expected = glm::angleAxis(glm::pi<float>() / 3.0f,
                                            glm::vec3{0.0f, 0.0f, 1.0f});
  expect(near(std::abs(glm::dot(halfway, expected)), 1.0f),
         "LINEAR rotation did not use spherical interpolation");
  expect(near(glm::dot(halfway, halfway), 1.0f), "sampled quaternion was not normalized");

  AnimationClip cubicClip;
  AnimationChannel cubic;
  cubic.interpolation = AnimationInterpolation::CubicSpline;
  AnimationKey first = key(2.0f, {0.0f, 0.0f, 0.0f, 0.0f});
  first.outTangent.x = 1.0f;
  AnimationKey last = key(6.0f, {0.0f, 0.0f, 0.0f, 0.0f});
  last.inTangent.x = 0.0f;
  cubic.keys = {first, last};
  cubicClip.channels.push_back(cubic);
  expect(near(sampleAnimation(skeleton, cubicClip, 4.0f).localTransforms[0].position.x, 0.5f),
         "CUBICSPLINE tangents were not scaled by the key interval");

  AnimationChannel cubicRotation;
  cubicRotation.path = AnimationPath::Rotation;
  cubicRotation.interpolation = AnimationInterpolation::CubicSpline;
  AnimationKey rotationFirst = key(0.0f, gltfQuat(identity));
  rotationFirst.outTangent.x = 1.0f;
  AnimationKey rotationLast = key(1.0f, gltfQuat(identity));
  cubicRotation.keys = {rotationFirst, rotationLast};
  AnimationClip cubicRotationClip;
  cubicRotationClip.channels.push_back(cubicRotation);
  const glm::quat cubicResult = sampleAnimation(skeleton, cubicRotationClip, 0.5f)
                                    .localTransforms[0].rotation;
  expect(near(glm::dot(cubicResult, cubicResult), 1.0f),
         "CUBICSPLINE quaternion result was not normalized");
}

void testCrossFade() {
  Skeleton skeleton;
  skeleton.nodes.resize(1);

  AnimationClip from;
  AnimationChannel fromTranslation;
  fromTranslation.path = AnimationPath::Translation;
  fromTranslation.keys = {key(0.0f, {0.0f, 0.0f, 0.0f, 0.0f}),
                          key(1.0f, {4.0f, 0.0f, 0.0f, 0.0f})};
  from.channels.push_back(fromTranslation);

  AnimationClip to;
  AnimationChannel toTranslation = fromTranslation;
  toTranslation.keys = {key(0.0f, {8.0f, 0.0f, 0.0f, 0.0f}),
                        key(1.0f, {12.0f, 0.0f, 0.0f, 0.0f})};
  to.channels.push_back(toTranslation);
  AnimationChannel toRotation;
  toRotation.path = AnimationPath::Rotation;
  const glm::quat turn = glm::angleAxis(glm::pi<float>() * (2.0f / 3.0f),
                                        glm::vec3{0.0f, 1.0f, 0.0f});
  toRotation.keys = {key(0.0f, gltfQuat(turn)), key(1.0f, gltfQuat(turn))};
  to.channels.push_back(toRotation);
  AnimationChannel toScale;
  toScale.path = AnimationPath::Scale;
  toScale.keys = {key(0.0f, {3.0f, 3.0f, 3.0f, 0.0f}),
                  key(1.0f, {3.0f, 3.0f, 3.0f, 0.0f})};
  to.channels.push_back(toScale);

  const SkeletonPose blend = crossFadeAnimations(skeleton, from, 0.5f, to, 0.5f, 0.25f);
  expect(near(blend.localTransforms[0].position.x, 4.0f) &&
             near(blend.localTransforms[0].scale, {1.5f, 1.5f, 1.5f}),
         "cross-fade did not blend translation and scale");
  const glm::quat expected = glm::angleAxis(glm::pi<float>() / 6.0f,
                                            glm::vec3{0.0f, 1.0f, 0.0f});
  expect(near(std::abs(glm::dot(blend.localTransforms[0].rotation, expected)), 1.0f),
         "cross-fade did not slerp rotations");
  expect(near(crossFadeAnimations(skeleton, from, 0.5f, to, 0.5f, 0.0f)
                  .localTransforms[0].position.x, 2.0f) &&
             near(crossFadeAnimations(skeleton, from, 0.5f, to, 0.5f, 1.0f)
                  .localTransforms[0].position.x, 10.0f),
         "cross-fade endpoints did not select their corresponding clip");
}

void testArbitraryHierarchyAndMeshLocalSkinPalettes() {
  Skeleton skeleton;
  skeleton.nodes.resize(4);
  skeleton.nodes[0].parent = 2;
  skeleton.nodes[0].rest.position = {2.0f, 0.0f, 0.0f};
  skeleton.nodes[1].parent = 2;
  skeleton.nodes[1].rest.position = {1.0f, 0.0f, 0.0f};
  skeleton.nodes[2].rest.position = {10.0f, 0.0f, 0.0f};
  skeleton.nodes[3].rest.position = {20.0f, 0.0f, 0.0f};

  Skin firstSkin;
  firstSkin.joints = {0};
  firstSkin.inverseBindMatrices = {glm::translate(glm::mat4{1.0f}, {-3.0f, 0.0f, 0.0f})};
  Skin secondSkin;
  secondSkin.joints = {3};
  secondSkin.inverseBindMatrices = {glm::translate(glm::mat4{1.0f}, {-8.0f, 0.0f, 0.0f})};
  skeleton.skins = {firstSkin, secondSkin};

  const SkeletonPose restPose = sampleAnimation(skeleton, AnimationClip{}, 0.0f);
  expect(near(glm::vec3{restPose.nodeWorldMatrices[0][3]}, {12.0f, 0.0f, 0.0f}) &&
             near(glm::vec3{restPose.nodeWorldMatrices[1][3]}, {11.0f, 0.0f, 0.0f}),
         "hierarchy propagation depended on parent node ordering");
  const std::vector<glm::mat4> firstPalette = jointPalette(skeleton, restPose, 0, 1);
  const std::vector<glm::mat4> secondPalette = jointPalette(skeleton, restPose, 1, 1);
  expect(firstPalette.size() == 1 && secondPalette.size() == 1 &&
             near(glm::vec3{firstPalette[0][3]}, {-2.0f, 0.0f, 0.0f}) &&
             near(glm::vec3{secondPalette[0][3]}, {1.0f, 0.0f, 0.0f}),
         "per-skin mesh-local palettes ignored joint indices or inverse binds");

  AnimationClip moveRoot;
  AnimationChannel rootMotion;
  rootMotion.node = 2;
  rootMotion.keys = {key(0.0f, {15.0f, 0.0f, 0.0f, 0.0f})};
  moveRoot.channels.push_back(rootMotion);
  const SkeletonPose animated = sampleAnimation(skeleton, moveRoot, 0.0f);
  const glm::mat4 actorWorld =
      glm::translate(glm::mat4{1.0f}, {100.0f, 0.0f, 0.0f});
  const glm::mat4 animatedMeshWorld = meshWorldMatrix(animated, 1, actorWorld);
  expect(near(glm::vec3{animatedMeshWorld[3]}, {116.0f, 0.0f, 0.0f}) &&
             near(glm::vec3{jointPalette(skeleton, animated, 0, 1)[0][3]}, {-2.0f, 0.0f, 0.0f}),
         "actor world transform leaked into or failed to apply with the local palette");
}

void testInvalidHierarchyAndSkinData() {
  Skeleton cyclic;
  cyclic.nodes.resize(2);
  cyclic.nodes[0].parent = 1;
  cyclic.nodes[1].parent = 0;
  bool cycleRejected = false;
  try {
    (void)sampleAnimation(cyclic, AnimationClip{}, 0.0f);
  } catch (const std::invalid_argument&) {
    cycleRejected = true;
  }
  expect(cycleRejected, "cyclic node hierarchy was not rejected");

  Skeleton skeleton;
  skeleton.nodes.resize(1);
  Skin skin;
  skin.joints = {0};
  skin.inverseBindMatrices = {glm::mat4{1.0f}, glm::mat4{1.0f}};
  skeleton.skins.push_back(skin);
  const SkeletonPose pose = sampleAnimation(skeleton, AnimationClip{}, 0.0f);
  bool bindCountRejected = false;
  try {
    (void)jointPalette(skeleton, pose, 0, 0);
  } catch (const std::invalid_argument&) {
    bindCountRejected = true;
  }
  expect(bindCountRejected, "mismatched inverse bind count was not rejected");
}

}  // namespace

int main() {
  try {
    testLinearStepAndRestDefaults();
    testQuaternionSlerpAndCubicTangents();
    testCrossFade();
    testArbitraryHierarchyAndMeshLocalSkinPalettes();
    testInvalidHierarchyAndSkinData();
    std::cout << "animation tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "animation test failed: " << error.what() << '\n';
    return 1;
  }
}
