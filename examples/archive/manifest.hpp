#pragma once

#include <wyrm/render3d.hpp>
#include "../cli.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cstddef>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <utility>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <span>
#include <iostream>

namespace wyrm::examples::archive {
struct AssetIdentityMetadata final {
  std::string component;
  std::string path;
  std::string sha256;
  std::uint64_t nodes = 0;
  std::uint64_t primitives = 0;
  std::uint64_t triangles = 0;
  std::uint64_t materials = 0;
  std::uint64_t images = 0;
};


struct JsonValue final {
  using Array = std::vector<JsonValue>;
  using Object = std::map<std::string, JsonValue, std::less<>>;
  std::variant<std::nullptr_t, bool, double, std::string, Array, Object> data = nullptr;
};

class JsonParser final {
 public:
  explicit JsonParser(std::string source) : source_(std::move(source)) {}
  JsonValue parse() {
    auto value = parseValue();
    whitespace();
    if (position_ != source_.size()) fail("trailing characters");
    return value;
  }

 private:
  [[noreturn]] void fail(std::string_view reason) const {
    throw std::runtime_error("shots manifest JSON at byte " + std::to_string(position_) + ": " + std::string(reason));
  }
  void whitespace() {
    while (position_ < source_.size() && (source_[position_] == ' ' || source_[position_] == '\n' ||
           source_[position_] == '\r' || source_[position_] == '\t')) ++position_;
  }
  bool take(char expected) {
    whitespace();
    if (position_ < source_.size() && source_[position_] == expected) { ++position_; return true; }
    return false;
  }
  std::string parseString() {
    if (!take('"')) fail("expected string");
    std::string result;
    while (position_ < source_.size()) {
      const char c = source_[position_++];
      if (c == '"') return result;
      if (c != '\\') { result.push_back(c); continue; }
      if (position_ == source_.size()) fail("unterminated escape");
      const char escaped = source_[position_++];
      switch (escaped) {
        case '"': case '\\': case '/': result.push_back(escaped); break;
        case 'b': result.push_back('\b'); break;
        case 'f': result.push_back('\f'); break;
        case 'n': result.push_back('\n'); break;
        case 'r': result.push_back('\r'); break;
        case 't': result.push_back('\t'); break;
        default: fail("unsupported escape (manifest strings should be UTF-8)");
      }
    }
    fail("unterminated string");
  }
  JsonValue parseValue() {
    whitespace();
    if (position_ >= source_.size()) fail("expected value");
    const char c = source_[position_];
    if (c == '{') {
      ++position_; JsonValue::Object object; whitespace();
      if (take('}')) return JsonValue{std::move(object)};
      do {
        whitespace(); auto key = parseString();
        if (!take(':')) fail("expected ':'");
        if (!object.emplace(std::move(key), parseValue()).second) fail("duplicate object key");
      } while (take(','));
      if (!take('}')) fail("expected '}'");
      return JsonValue{std::move(object)};
    }
    if (c == '[') {
      ++position_; JsonValue::Array array; whitespace();
      if (take(']')) return JsonValue{std::move(array)};
      do { array.push_back(parseValue()); } while (take(','));
      if (!take(']')) fail("expected ']'");
      return JsonValue{std::move(array)};
    }
    if (c == '"') return JsonValue{parseString()};
    if (source_.compare(position_, 4, "true") == 0) { position_ += 4; return JsonValue{true}; }
    if (source_.compare(position_, 5, "false") == 0) { position_ += 5; return JsonValue{false}; }
    if (source_.compare(position_, 4, "null") == 0) { position_ += 4; return JsonValue{nullptr}; }
    const auto start = position_;
    if (source_[position_] == '-') ++position_;
    while (position_ < source_.size() && ((source_[position_] >= '0' && source_[position_] <= '9') ||
           source_[position_] == '.' || source_[position_] == 'e' || source_[position_] == 'E' ||
           source_[position_] == '+' || source_[position_] == '-')) ++position_;
    if (start == position_) fail("invalid value");
    try { return JsonValue{std::stod(source_.substr(start, position_ - start))}; }
    catch (...) { fail("invalid number"); }
  }
  std::string source_;
  std::size_t position_ = 0;
};

inline const JsonValue& member(const JsonValue& value, std::string_view key) {
  const auto* object = std::get_if<JsonValue::Object>(&value.data);
  if (!object) throw std::runtime_error("shots manifest: expected object while reading '" + std::string(key) + "'");
  const auto found = object->find(key);
  if (found == object->end()) throw std::runtime_error("shots manifest: missing field '" + std::string(key) + "'");
  return found->second;
}
inline double number(const JsonValue& value, std::string_view name) {
  if (const auto* result = std::get_if<double>(&value.data)) return *result;
  throw std::runtime_error("shots manifest: '" + std::string(name) + "' must be numeric");
}
inline std::string string(const JsonValue& value, std::string_view name) {
  if (const auto* result = std::get_if<std::string>(&value.data)) return *result;
  throw std::runtime_error("shots manifest: '" + std::string(name) + "' must be a string");
}
inline const JsonValue::Array& array(const JsonValue& value, std::string_view name) {
  if (const auto* result = std::get_if<JsonValue::Array>(&value.data)) return *result;
  throw std::runtime_error("shots manifest: '" + std::string(name) + "' must be an array");
}
inline glm::vec3 vector3(const JsonValue& value, std::string_view name) {
  const auto& values = array(value, name);
  if (values.size() != 3) throw std::runtime_error("shots manifest: '" + std::string(name) + "' must have 3 values");
  return {static_cast<float>(number(values[0], name)), static_cast<float>(number(values[1], name)),
          static_cast<float>(number(values[2], name))};
}
inline std::uint32_t uint32(const JsonValue& value, std::string_view name) {
  const auto parsed = number(value, name);
  if (parsed < 0 || parsed > 4294967295.0 || std::floor(parsed) != parsed)
    throw std::runtime_error("shots manifest: '" + std::string(name) + "' must be an unsigned integer");
  return static_cast<std::uint32_t>(parsed);
}
inline float floatField(const JsonValue& value, std::string_view name) {
  return static_cast<float>(number(member(value, name), name));
}
inline glm::vec3 vecField(const JsonValue& value, std::string_view name) {
  return vector3(member(value, name), name);
}

struct CameraPose final {
  glm::vec3 position{};
  glm::vec3 target{};
  glm::vec3 up{0, 1, 0};
  float fovDeg = 34;
  float nearPlane = .1f;
  float farPlane = 100;
};
struct PathKeyframe final { std::uint32_t frame = 0; CameraPose camera; };
struct ShotManifest final {
  std::uint32_t schemaVersion = 0;
  std::string version;
  std::string stage;
  std::string sceneId;
  std::string geometryMode;
  std::string geometrySource;
  std::string geometrySourceRevision;
  std::uint32_t seed = 0;
  std::uint32_t fixedStepHz = 60;
  std::uint32_t width = 1280, height = 720;
  JsonValue geometryParameters;
  JsonValue sceneInputs;
  std::map<std::string, CameraPose, std::less<>> cameras;
  std::uint32_t pathFrameCount = 0;
  std::uint32_t pathFps = 0;
  std::string pathInterpolation;
  std::vector<PathKeyframe> pathKeyframes;
  wyrm::render3d::SkySettings sky;
  wyrm::render3d::Lighting lighting;
};

inline CameraPose parseCamera(const JsonValue& value) {
  return {vecField(value, "position"), vecField(value, "target"), vecField(value, "up"),
          floatField(value, "fovDeg"), floatField(value, "near"), floatField(value, "far")};
}
inline ShotManifest loadManifest(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) throw std::runtime_error("cannot open shots manifest: " + path.string());
  std::ostringstream bytes; bytes << input.rdbuf();
  const auto root = JsonParser(bytes.str()).parse();
  ShotManifest result;
  result.schemaVersion = uint32(member(root, "schemaVersion"), "schemaVersion");
  if (result.schemaVersion != 1) throw std::runtime_error("unsupported shots manifest schemaVersion " + std::to_string(result.schemaVersion));
  result.version = string(member(root, "version"), "version");
  result.stage = string(member(root, "stage"), "stage");
  JsonValue::Object sceneInputs;
  sceneInputs.emplace("scene", member(root, "scene"));
  sceneInputs.emplace("resolution", member(root, "resolution"));
  sceneInputs.emplace("cameras", member(root, "cameras"));
  sceneInputs.emplace("path", member(root, "path"));
  sceneInputs.emplace("sky", member(root, "sky"));
  sceneInputs.emplace("lighting", member(root, "lighting"));
  result.sceneInputs = JsonValue{std::move(sceneInputs)};
  const auto& scene = member(root, "scene");
  result.sceneId = string(member(scene, "id"), "scene.id");
  result.geometryMode = string(member(scene, "geometry"), "scene.geometry");
  result.geometrySource = string(member(scene, "geometrySource"), "scene.geometrySource");
  result.geometrySourceRevision = string(member(scene, "geometrySourceRevision"), "scene.geometrySourceRevision");
  result.seed = uint32(member(scene, "seed"), "scene.seed");
  result.fixedStepHz = uint32(member(scene, "fixedStepHz"), "scene.fixedStepHz");
  result.geometryParameters = member(scene, "parameters");
  const auto& resolution = member(root, "resolution");
  result.width = uint32(member(resolution, "width"), "resolution.width");
  result.height = uint32(member(resolution, "height"), "resolution.height");
  const auto& cameras = member(root, "cameras");
  const auto* cameraObject = std::get_if<JsonValue::Object>(&cameras.data);
  if (!cameraObject || cameraObject->empty()) throw std::runtime_error("shots manifest: cameras must be a non-empty object");
  for (const auto& [name, value] : *cameraObject) result.cameras.emplace(name, parseCamera(value));
  const auto& pathObject = member(root, "path");
  result.pathFrameCount = uint32(member(pathObject, "frameCount"), "path.frameCount");
  result.pathFps = uint32(member(pathObject, "fps"), "path.fps");
  result.pathInterpolation = string(member(pathObject, "interpolation"), "path.interpolation");
  if (result.pathInterpolation != "cubic-hermite-catmull-rom-endpoint-eased")
    throw std::runtime_error("unsupported path interpolation: " + result.pathInterpolation);
  for (const auto& key : array(member(pathObject, "keyframes"), "path.keyframes"))
    result.pathKeyframes.push_back({uint32(member(key, "frame"), "path.keyframe.frame"), parseCamera(key)});
  if (result.pathFrameCount == 0 || result.pathFps != result.fixedStepHz || result.pathKeyframes.empty())
    throw std::runtime_error("shots manifest: path needs keyframes and fps equal to fixedStepHz");
  std::sort(result.pathKeyframes.begin(), result.pathKeyframes.end(), [](auto& a, auto& b) { return a.frame < b.frame; });
  if (result.pathKeyframes.front().frame != 0 || result.pathKeyframes.back().frame != result.pathFrameCount - 1)
    throw std::runtime_error("shots manifest: path keyframes must span frames 0 through frameCount-1");
  for (std::size_t i = 1; i < result.pathKeyframes.size(); ++i)
    if (result.pathKeyframes[i - 1].frame >= result.pathKeyframes[i].frame)
      throw std::runtime_error("shots manifest: path keyframe frames must be strictly increasing");
  const auto& sky = member(root, "sky");
  result.sky.enabled = std::get_if<bool>(&member(sky, "enabled").data) ? std::get<bool>(member(sky, "enabled").data) : true;
  result.sky.zenithColor = vecField(sky, "zenithColor");
  result.sky.horizonColor = vecField(sky, "horizonColor");
  result.sky.starColor = vecField(sky, "starColor");
  result.sky.fogColor = vecField(sky, "fogColor");
  result.sky.starDensity = floatField(sky, "starDensity");
  result.sky.fogDensity = floatField(sky, "fogDensity");
  const auto& lighting = member(root, "lighting");
  result.lighting.ambientColor = vecField(lighting, "ambientColor");
  const auto& directional = member(lighting, "directional");
  result.lighting.directional.direction = vecField(directional, "direction");
  result.lighting.directional.color = vecField(directional, "color");
  result.lighting.directional.intensity = floatField(directional, "intensity");
  result.lighting.directional.shadowExtent = floatField(directional, "shadowExtent");
  result.lighting.directional.shadowNear = floatField(directional, "shadowNear");
  result.lighting.directional.shadowFar = floatField(directional, "shadowFar");
  result.lighting.directional.shadowMapSize = uint32(member(directional, "shadowMapSize"), "shadowMapSize");
  const auto& points = array(member(lighting, "pointLights"), "lighting.pointLights");
  if (points.size() > result.lighting.pointLights.size()) throw std::runtime_error("shots manifest supports at most four point lights");
  result.lighting.pointLightCount = static_cast<std::uint32_t>(points.size());
  for (std::size_t i = 0; i < points.size(); ++i) {
    auto& light = result.lighting.pointLights[i];
    light.position = vecField(points[i], "position"); light.color = vecField(points[i], "color");
    light.intensity = floatField(points[i], "intensity"); light.range = floatField(points[i], "range");
    light.glowRadius = floatField(points[i], "glowRadius");
  }
  return result;
}

inline CameraPose cameraAt(const ShotManifest& manifest, std::string_view name, std::uint32_t frame = 0) {
  if (name != "path") {
    const auto found = manifest.cameras.find(name);
    if (found == manifest.cameras.end()) throw std::runtime_error("unknown camera '" + std::string(name) + "' in shots manifest");
    return found->second;
  }
  if (frame >= manifest.pathFrameCount) throw std::runtime_error("path frame must be in [0, " + std::to_string(manifest.pathFrameCount - 1) + "]");
  const auto& keys = manifest.pathKeyframes;
  auto upper = std::upper_bound(keys.begin(), keys.end(), frame,
                                [](std::uint32_t value, const PathKeyframe& key) { return value < key.frame; });
  if (upper == keys.begin()) return upper->camera;
  if (upper == keys.end()) return keys.back().camera;
  const std::size_t segment = static_cast<std::size_t>(upper - keys.begin() - 1);
  const auto& a = keys[segment]; const auto& b = keys[segment + 1];
  const float span = float(b.frame - a.frame);
  const float t = float(frame - a.frame) / span;
  const float t2 = t * t, t3 = t2 * t;
  const float h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t;
  const float h01 = -2 * t3 + 3 * t2, h11 = t3 - t2;
  const auto vectorTangent = [&](std::size_t index, auto component) {
    if (index == 0 || index + 1 == keys.size()) return glm::vec3(0);
    const auto& before = keys[index - 1]; const auto& after = keys[index + 1];
    return (component(after.camera) - component(before.camera)) *
           (span / float(after.frame - before.frame));
  };
  const auto scalarTangent = [&](std::size_t index, auto component) {
    if (index == 0 || index + 1 == keys.size()) return 0.f;
    const auto& before = keys[index - 1]; const auto& after = keys[index + 1];
    return (component(after.camera) - component(before.camera)) *
           (span / float(after.frame - before.frame));
  };
  const auto hermite = [&](float p0, float p1, float m0, float m1) {
    return h00 * p0 + h10 * m0 + h01 * p1 + h11 * m1;
  };
  const auto hermite3 = [&](glm::vec3 p0, glm::vec3 p1, glm::vec3 m0, glm::vec3 m1) {
    return h00 * p0 + h10 * m0 + h01 * p1 + h11 * m1;
  };
  CameraPose result;
  result.position = hermite3(a.camera.position, b.camera.position,
      vectorTangent(segment, [](const CameraPose& value) { return value.position; }),
      vectorTangent(segment + 1, [](const CameraPose& value) { return value.position; }));
  result.target = hermite3(a.camera.target, b.camera.target,
      vectorTangent(segment, [](const CameraPose& value) { return value.target; }),
      vectorTangent(segment + 1, [](const CameraPose& value) { return value.target; }));
  result.up = glm::normalize(glm::mix(a.camera.up, b.camera.up, t));
  result.fovDeg = hermite(a.camera.fovDeg, b.camera.fovDeg,
      scalarTangent(segment, [](const CameraPose& value) { return value.fovDeg; }),
      scalarTangent(segment + 1, [](const CameraPose& value) { return value.fovDeg; }));
  result.nearPlane = glm::mix(a.camera.nearPlane, b.camera.nearPlane, t);
  result.farPlane = glm::mix(a.camera.farPlane, b.camera.farPlane, t);
  return result;
}
inline bool near(float a, float b) { return std::abs(a - b) <= 0.001f; }
inline bool near(glm::vec3 a, glm::vec3 b) {
  return near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z);
}
inline void verifySceneInputs(const wyrm::Scene& scene, const ShotManifest& manifest) {
  const auto& actual = scene.lighting.directional;
  const auto& locked = manifest.lighting.directional;
  bool matches = near(scene.lighting.ambientColor, manifest.lighting.ambientColor) &&
      near(actual.direction, locked.direction) && near(actual.color, locked.color) &&
      near(actual.intensity, locked.intensity) && near(actual.shadowExtent, locked.shadowExtent) &&
      near(actual.shadowNear, locked.shadowNear) && near(actual.shadowFar, locked.shadowFar) &&
      actual.shadowMapSize == locked.shadowMapSize && scene.lighting.pointLightCount == manifest.lighting.pointLightCount &&
      scene.sky.enabled == manifest.sky.enabled && near(scene.sky.zenithColor, manifest.sky.zenithColor) &&
      near(scene.sky.horizonColor, manifest.sky.horizonColor) && near(scene.sky.starColor, manifest.sky.starColor) &&
      near(scene.sky.fogColor, manifest.sky.fogColor) && near(scene.sky.starDensity, manifest.sky.starDensity) &&
      near(scene.sky.fogDensity, manifest.sky.fogDensity);
  for (std::uint32_t i = 0; matches && i < scene.lighting.pointLightCount; ++i) {
    const auto& live = scene.lighting.pointLights[i];
    const auto& expected = manifest.lighting.pointLights[i];
    matches = near(live.position, expected.position) && near(live.color, expected.color) &&
        near(live.intensity, expected.intensity) && near(live.range, expected.range) &&
        near(live.glowRadius, expected.glowRadius);
  }
  if (!matches)
    throw std::runtime_error("procedural scene inputs differ from the frozen shots manifest; refusing an archive capture");
}
inline void applyScene(wyrm::Scene& scene, const CameraPose& camera) {
  scene.camera.position = camera.position; scene.camera.target = camera.target; scene.camera.up = camera.up;
  scene.camera.verticalFovRadians = glm::radians(camera.fovDeg);
  scene.camera.nearPlane = camera.nearPlane; scene.camera.farPlane = camera.farPlane;
}

inline wyrm::render3d::DebugView debugView(std::string_view name) {
  using wyrm::render3d::DebugView;
  if (name == "final") return DebugView::Final;
  if (name == "linear") return DebugView::Linear;
  if (name == "normal") return DebugView::Normal;
  if (name == "roughness") return DebugView::Roughness;
  if (name == "depth") return DebugView::Depth;
  if (name == "shadow") return DebugView::Shadow;
  if (name == "ao") return DebugView::AO;
  if (name == "bloom") return DebugView::Bloom;
  if (name == "metallic") return DebugView::Metallic;
  if (name == "albedo") return DebugView::Albedo;
  throw std::invalid_argument("unsupported render debug view: " + std::string(name));
}

inline void applyRenderSettings(wyrm::render3d::Renderer& renderer, const wyrm::examples::CommandLine& options) {
  auto settings = renderer.settings();
  settings.debugView = debugView(options.debug);
  settings.exposureEV = options.exposure.value_or(-0.75f);
  const auto toggle = [&](const std::string& effect, bool enabled) {
    if (effect == "ibl") settings.ibl = enabled;
    else if (effect == "ao") settings.ao = enabled;
    else if (effect == "volume") settings.volume = enabled;
    else if (effect == "bloom") settings.bloom = enabled;
    else if (effect == "aa") settings.aa = enabled;
    else if (effect == "point-glow") settings.pointGlow = enabled;
    else if (effect == "fog") settings.fog = enabled;
    else throw std::invalid_argument("unsupported render effect: " + effect);
  };
  for (const auto& effect : options.disableEffects) toggle(effect, false);
  for (const auto& effect : options.enableEffects) toggle(effect, true);
  renderer.setSettings(settings);
}

inline std::string escape(std::string_view text) {
  std::string result = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\') { result.push_back('\\'); result.push_back(c); }
    else if (c == '\n') result += "\\n";
    else if (c == '\r') result += "\\r";
    else if (c == '\t') result += "\\t";
    else result.push_back(c);
  }
  result.push_back('"'); return result;
}

inline void emitFinalCaptureEvent(const std::filesystem::path& image) {
  if (!image.empty())
    std::cout << "CAPTURE_FINAL_JSON {\"screenshot\":" << escape(image.generic_string()) << "}\n";
}
inline std::string serialize(const JsonValue& value) {
  if (std::holds_alternative<std::nullptr_t>(value.data)) return "null";
  if (const auto* b = std::get_if<bool>(&value.data)) return *b ? "true" : "false";
  if (const auto* n = std::get_if<double>(&value.data)) { std::ostringstream out; out << std::setprecision(9) << *n; return out.str(); }
  if (const auto* s = std::get_if<std::string>(&value.data)) return escape(*s);
  if (const auto* a = std::get_if<JsonValue::Array>(&value.data)) {
    std::string out = "["; for (std::size_t i = 0; i < a->size(); ++i) { if (i) out += ','; out += serialize((*a)[i]); } return out + ']';
  }
  const auto& object = std::get<JsonValue::Object>(value.data); std::string out = "{"; bool first = true;
  for (const auto& [key, entry] : object) { if (!first) out += ','; first = false; out += escape(key) + ':' + serialize(entry); }
  return out + '}';
}

inline JsonValue assetIdentityValue(const AssetIdentityMetadata& asset) {
  JsonValue::Object stats;
  stats.emplace("images", JsonValue{double(asset.images)});
  stats.emplace("materials", JsonValue{double(asset.materials)});
  stats.emplace("nodes", JsonValue{double(asset.nodes)});
  stats.emplace("primitives", JsonValue{double(asset.primitives)});
  stats.emplace("triangles", JsonValue{double(asset.triangles)});
  JsonValue::Object identity;
  identity.emplace("component", JsonValue{asset.component});
  identity.emplace("path", JsonValue{asset.path});
  identity.emplace("sha256", JsonValue{asset.sha256});
  identity.emplace("stats", JsonValue{std::move(stats)});
  return JsonValue{std::move(identity)};
}

inline JsonValue assetIdentitiesValue(std::span<const AssetIdentityMetadata> assets) {
  if (assets.size() == 1) return assetIdentityValue(assets.front());
  JsonValue::Array identities;
  identities.reserve(assets.size());
  for (const auto& asset : assets) identities.push_back(assetIdentityValue(asset));
  return JsonValue{std::move(identities)};
}

inline std::string renderGraphLabelsJson(std::string_view graphJson) {
  const auto graph = JsonParser(std::string(graphJson)).parse();
  const auto& passes = array(member(graph, "passes"), "renderGraph.passes");
  JsonValue::Array labels;
  labels.reserve(passes.size());
  for (const auto& pass : passes)
    labels.emplace_back(string(member(pass, "label"), "renderGraph pass label"));
  return serialize(JsonValue{std::move(labels)});
}
inline std::string vectorJson(glm::vec3 value) {
  std::ostringstream out; out << std::setprecision(9) << '[' << value.x << ',' << value.y << ',' << value.z << ']'; return out.str();
}
inline std::string matrixJson(const glm::mat4& value) {
  std::ostringstream out; out << std::setprecision(9) << '['; bool first = true;
  for (int column = 0; column < 4; ++column) for (int row = 0; row < 4; ++row) {
    if (!first) out << ',';
    first = false;
    out << value[column][row];
  }
  return out.str() + ']';
}
inline std::string sceneParametersJson(const wyrm::Scene& scene) {
  const auto& light = scene.lighting.directional;
  std::size_t vertices = 0, triangles = 0;
  for (const auto& object : scene.objects) {
    if (!object.mesh) continue;
    vertices += object.mesh->vertices.size();
    triangles += object.mesh->indices.size() / 3;
  }
  std::ostringstream out; out << std::setprecision(9)
      << "{\"objectCount\":" << scene.objects.size() << ",\"vertexCount\":" << vertices
      << ",\"triangleCount\":" << triangles << ",\"materials\":[";
  bool first = true;
  for (std::size_t i = 0; i < scene.objects.size(); ++i) {
    const auto& object = scene.objects[i];
    if (!object.material) continue;
    if (!first) out << ',';
    first = false;
    const auto& material = *object.material;
    out << "{\"objectIndex\":" << i << ",\"baseColor\":[" << material.baseColor.r << ',' << material.baseColor.g << ','
        << material.baseColor.b << ',' << material.baseColor.a << "],\"metallic\":" << material.metallic
        << ",\"roughness\":" << material.roughness << ",\"emissive\":" << vectorJson(material.emissive)
        << ",\"baseColorTexture\":" << escape(material.baseColorTexture.generic_string())
        << ",\"metallicRoughnessTexture\":" << escape(material.metallicRoughnessTexture.generic_string())
        << ",\"normalTexture\":" << escape(material.normalTexture.generic_string())
        << ",\"emissiveTexture\":" << escape(material.emissiveTexture.generic_string()) << '}';
  }
  out << "],\"ambientColor\":" << vectorJson(scene.lighting.ambientColor)
      << ",\"directional\":{\"direction\":" << vectorJson(light.direction) << ",\"color\":" << vectorJson(light.color)
      << ",\"intensity\":" << light.intensity << ",\"shadowExtent\":" << light.shadowExtent
      << ",\"shadowNear\":" << light.shadowNear << ",\"shadowFar\":" << light.shadowFar
      << ",\"shadowMapSize\":" << light.shadowMapSize << "},\"pointLights\":[";
  for (std::uint32_t i = 0; i < scene.lighting.pointLightCount; ++i) {
    if (i) out << ',';
    const auto& point = scene.lighting.pointLights[i];
    out << "{\"position\":" << vectorJson(point.position) << ",\"color\":" << vectorJson(point.color)
        << ",\"intensity\":" << point.intensity << ",\"range\":" << point.range << ",\"glowRadius\":" << point.glowRadius << '}';
  }
  out << "],\"sky\":{\"enabled\":" << (scene.sky.enabled ? "true" : "false")
      << ",\"zenithColor\":" << vectorJson(scene.sky.zenithColor) << ",\"horizonColor\":" << vectorJson(scene.sky.horizonColor)
      << ",\"starColor\":" << vectorJson(scene.sky.starColor) << ",\"fogColor\":" << vectorJson(scene.sky.fogColor)
      << ",\"starDensity\":" << scene.sky.starDensity << ",\"fogDensity\":" << scene.sky.fogDensity << "}}";
  return out.str();
}
inline void writeMetadata(const std::filesystem::path& path, const ShotManifest& manifest, std::string_view stage,
                          std::string_view sourceCommit, std::string_view shaderHashesJson,
                          std::string_view geometrySha256, std::string_view cameraName, std::uint32_t frame,
                          std::uint32_t width, std::uint32_t height, const wyrm::Scene& scene,
                          const std::filesystem::path& image, const wyrm::render3d::Renderer* renderer = nullptr,
                          std::span<const AssetIdentityMetadata> assets = {}) {
  const auto& camera = scene.camera;
  const auto view = camera.view();
  const auto projection = camera.projection(float(width) / float(height));
  std::string renderSettings;
  if (stage == "A") {
    JsonValue::Object effects;
    effects.emplace("aa", JsonValue{false});
    effects.emplace("ao", JsonValue{false});
    effects.emplace("bloom", JsonValue{false});
    effects.emplace("directionalShadows", JsonValue{true});
    effects.emplace("fog", JsonValue{true});
    effects.emplace("ibl", JsonValue{false});
    effects.emplace("point-glow", JsonValue{true});
    effects.emplace("volume", JsonValue{false});
    JsonValue::Object renderObject;
    renderObject.emplace("colorTarget", JsonValue{std::string("RGBA8_UNORM")});
    renderObject.emplace("debugMode", JsonValue{std::string("final")});
    renderObject.emplace("effectControlsAvailable", JsonValue{false});
    renderObject.emplace("effects", JsonValue{std::move(effects)});
    renderObject.emplace("fixedStepHz", JsonValue{double(manifest.fixedStepHz)});
    renderObject.emplace("pipeline", JsonValue{std::string("first-light-original")});
    renderSettings = serialize(JsonValue{std::move(renderObject)});
  } else {
    if (!renderer) throw std::invalid_argument("B/C metadata requires the live renderer settings and graph");
    if (renderer->lastGraph().empty()) throw std::runtime_error("B/C metadata requires an executed renderFrame graph");
    renderSettings = renderer->settingsJson();
  }
  std::error_code ec;
  if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
  if (ec) throw std::runtime_error("cannot create metadata directory: " + ec.message());
  std::ofstream out(path, std::ios::binary);
  if (!out) throw std::runtime_error("cannot write metadata: " + path.string());
  out << std::setprecision(9)
      << "{\n  \"schemaVersion\": 1,\n  \"stage\": " << escape(stage)
      << ",\n  \"manifestVersion\": " << escape(manifest.version) << ",\n  \"manifestStage\": " << escape(manifest.stage)
      << ",\n  \"camera\": {\"id\": " << escape(cameraName) << ", \"position\": " << vectorJson(camera.position)
      << ", \"target\": " << vectorJson(camera.target) << ", \"up\": " << vectorJson(camera.up)
      << ", \"fovDeg\": " << glm::degrees(camera.verticalFovRadians)
      << ", \"near\": " << camera.nearPlane << ", \"far\": " << camera.farPlane
      << ", \"matricesColumnMajor\": {\"view\": " << matrixJson(view) << ", \"projection\": " << matrixJson(projection)
      << ", \"viewProjection\": " << matrixJson(projection * view) << "}},\n"
      << "  \"frame\": " << frame << ",\n  \"width\": " << width << ",\n  \"height\": " << height << ",\n"
      << "  \"dimensions\": {\"width\": " << width << ", \"height\": " << height << "},\n"
      << "  \"fixedTimeSeconds\": " << (double(frame) / manifest.fixedStepHz) << ",\n"
      << "  \"buildIdentity\": {\"stage\": " << escape(stage) << ", \"sourceCommit\": " << escape(sourceCommit)
      << ", \"shaderHashes\": " << shaderHashesJson << ", \"geometrySourceSha256\": " << escape(geometrySha256) << "},\n"
      << "  \"sceneInputs\": " << serialize(manifest.sceneInputs) << ",\n"
      << "  \"liveSceneParameters\": " << sceneParametersJson(scene) << ",\n"
      << "  \"renderSettings\": " << renderSettings << ",\n";
  if (!assets.empty())
    out << "  \"assetIdentity\": " << serialize(assetIdentitiesValue(assets)) << ",\n";
  if (stage != "A" && renderer) out << "  \"renderGraph\": " << escape(renderer->lastGraph()) << ",\n";
  out << "  \"image\": " << escape(image.generic_string()) << "\n}\n";
  if (!out) throw std::runtime_error("failed while writing metadata: " + path.string());
}
inline void enrichBenchmarkAssetIdentity(const std::filesystem::path& path,
                                         std::span<const AssetIdentityMetadata> assets,
                                         std::string_view sourceShaderHashesJson,
                                         std::string_view effectiveSettingsJson,
                                         std::string_view renderGraphJson) {
  if (assets.empty()) throw std::invalid_argument("benchmark asset identity list is empty");
  std::ifstream input(path, std::ios::binary);
  if (!input) throw std::runtime_error("cannot read benchmark JSON: " + path.string());
  const std::string bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
  const JsonValue root = JsonParser(bytes).parse();
  const auto* object = std::get_if<JsonValue::Object>(&root.data);
  if (!object) throw std::runtime_error("benchmark JSON root must be an object");
  if (!object->contains("render_settings") || !object->contains("render_graph"))
    throw std::runtime_error("benchmark JSON is missing effective render settings or graph");
  (void)JsonParser(std::string(effectiveSettingsJson)).parse();
  (void)JsonParser(std::string(renderGraphJson)).parse();
  (void)JsonParser(std::string(sourceShaderHashesJson)).parse();

  auto insertion = bytes.find_last_not_of(" \t\r\n");
  if (insertion == std::string::npos || bytes[insertion] != '}')
    throw std::runtime_error("benchmark JSON does not end with an object");
  while (insertion > 0 && (bytes[insertion - 1] == ' ' || bytes[insertion - 1] == '\t' ||
                           bytes[insertion - 1] == '\r' || bytes[insertion - 1] == '\n'))
    --insertion;
  std::string enrichment = ",\n  \"assetIdentity\":" + serialize(assetIdentitiesValue(assets));
  enrichment += ",\n  \"effectiveRenderSettings\":" + std::string(effectiveSettingsJson);
  enrichment += ",\n  \"renderGraph\":" + std::string(renderGraphJson);
  enrichment += ",\n  \"sourceShaderHashes\":" + std::string(sourceShaderHashesJson);
  std::string updated = bytes;
  updated.insert(insertion, enrichment);

  const auto temp = std::filesystem::path(path.string() + ".tmp");
  {
    std::ofstream output(temp, std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("cannot write benchmark identity temp file: " + temp.string());
    output << updated;
    if (!output) throw std::runtime_error("failed writing benchmark identity temp file: " + temp.string());
  }
  std::error_code error;
  std::filesystem::rename(temp, path, error);
  if (error) {
    std::filesystem::remove(temp);
    throw std::runtime_error("cannot atomically publish benchmark asset identity: " + error.message());
  }
}

}  // namespace wyrm::examples::archive
